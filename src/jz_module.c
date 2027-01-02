#include "jz_module.h"

#include "jz_lexer.h"
#include "jz_system.h"
#include "jz_util.h"

#include <stdio.h>
#include <string.h>

#define JZ_MODULE_EXTENSION ".jz"

typedef struct
{
  jz_module** modules;
  jz_module** last;
  jz_module* loading;
  jz_package* packages;
  jz_loader source_loader;
  const jz_directory* directories;
  jz_manifest** manifests;
  jz_program_file** files;
  const char* directory;
  jz_reporter* reporter;
  jz_arena* arena;
  jz_arena* names;
  jz_names* known;
} jz_module_loader;

static const char* const jz_libraries[] = {
  "console", "fs", "json", "math", "process", "result", "syntax",
};

bool
jz_source_set(jz_source* source, const char* text, size_t length)
{
  char* copy = jz_arena_alloc(source->arena, length + 1);
  if (!copy) {
    return false;
  }

  if (length > 0) {
    memcpy(copy, text, length);
  }
  copy[length] = 0;
  source->text = copy;
  return true;
}

bool
jz_source_read(jz_source* source, const char* path)
{
  FILE* file = jz_system_open(path, "rb");
  if (!file) {
    return false;
  }

  char* text = NULL;
  long end = fseek(file, 0, SEEK_END) == 0 ? ftell(file) : -1;
  if (end >= 0 && fseek(file, 0, SEEK_SET) == 0) {
    size_t size = (size_t)end;
    text = jz_arena_alloc(source->arena, size + 1);
    if (text && fread(text, 1, size, file) == size) {
      text[size] = 0;
    } else {
      text = NULL;
    }
  }

  fclose(file);
  size_t length = strlen(path) + 1;
  char* copy = text ? jz_arena_alloc(source->arena, length) : NULL;
  if (!copy) {
    return false;
  }

  memcpy(copy, path, length);
  source->text = text;
  source->path = copy;
  return true;
}

bool
jz_source_is_import(const jz_source* source)
{
  return source->is_import;
}

const char*
jz_loader_read(jz_loader loader,
               jz_arena* arena,
               const char* path,
               const char** disk)
{
  jz_source source = {.arena = arena};
  bool ok = loader.fn ? loader.fn(&source, path, loader.user)
                      : jz_source_read(&source, path);
  if (disk) {
    *disk = source.path;
  }
  return ok ? source.text : NULL;
}

/* Joins the parts of the path, which has at least one */
static char*
jz_module_join(jz_arena* arena,
               const jz_ast_node* path,
               char separator,
               const char* extension)
{
  size_t size = strlen(extension) + 1;
  const jz_ast_node* item = path->children.first;
  for (; item; item = item->next) {
    const jz_ast_node* part = item;
    if (part->kind == JZ_AST_NODE_RULE) {
      part = part->children.last;
    }
    size += part->token->ident.length + 1;
  }

  char* joined = jz_arena_alloc(arena, size);
  if (!joined) {
    return NULL;
  }

  char* out = joined;
  for (item = path->children.first; item; item = item->next) {
    const jz_ast_node* part = item;
    if (part->kind == JZ_AST_NODE_RULE) {
      part = part->children.last;
      *out++ = separator;
    }
    memcpy(out, part->token->ident.start, part->token->ident.length);
    out += part->token->ident.length;
  }

  strcpy(out, extension);
  return joined;
}

const char*
jz_module_library_name(jz_id name)
{
  for (size_t i = 0; i < jz_countof(jz_libraries); ++i) {
    if (name == jz_id_of(jz_libraries[i])) {
      return jz_libraries[i];
    }
  }

  return NULL;
}

bool
jz_module_is_library(jz_id name)
{
  return jz_module_library_name(name) != NULL;
}

/* The token is where the name comes from */
static bool
jz_module_add_name(jz_module_loader* loader,
                   const jz_token* token,
                   const char* text,
                   size_t length,
                   jz_id id)
{
  const jz_known_name* other;
  if (!jz_names_add(loader->known, text, length, id, &other)) {
    jz_report_out_of_memory(loader->reporter);
    return false;
  }
  if (!other) {
    return true;
  }

  jz_report_mistake(loader->reporter,
                    token->file,
                    token->line,
                    token->column,
                    JZ_NAMES_CLASH, (int)other->length,
                    other->text,
                    (int)length,
                    text);
  return false;
}

static bool
jz_module_add_names(jz_module_loader* loader, const jz_module* module)
{
  for (size_t i = 0; i < module->tokens.count; ++i) {
    const jz_token* token = &module->tokens.items[i];
    bool ok = true;
    if (token->kind == JZ_TOKEN_IDENT) {
      ok = jz_module_add_name(loader, token, token->ident.start,
                              token->ident.length, token->ident.id);
    } else if (token->kind == JZ_TOKEN_KEYWORD) {
      /* Fields can have the same names */
      const char* text = jz_token_keyword_spelling(token->keyword);
      ok = jz_module_add_name(loader, token, text, strlen(text),
                              jz_id_of(text));
    }
    if (!ok) {
      return false;
    }
  }

  return true;
}

/* Returns NULL after an error */
static const jz_package*
jz_module_package(jz_module_loader* loader, const jz_module* module)
{
  bool is_named = module->manifest || jz_module_is_library(module->name.id);
  jz_name name = is_named ? module->name : (jz_name){0};
  const jz_package* found = loader->packages;
  while (found && found->name.id != name.id) {
    found = found->next;
  }
  if (found) {
    return found;
  }

  jz_package* package = jz_arena_alloc(loader->arena, sizeof(*package));
  if (!package) {
    jz_report_out_of_memory(loader->reporter);
    return NULL;
  }

  *package = (jz_package){.name = name, .next = loader->packages};
  loader->packages = package;
  return package;
}

/* The library comes from the same place. Returns false without such a file */
static bool
jz_module_read(const jz_module_loader* loader,
               const char* file,
               jz_source* source)
{
  *source = (jz_source){.arena = loader->arena, .is_import = true};
  jz_loader host = loader->source_loader;
  if (host.fn) {
    return host.fn(source, file, host.user) && source->text;
  }

  size_t size = strlen(loader->directory) + strlen(file) + 1;
  char* path = jz_arena_alloc(loader->arena, size);
  if (!path) {
    return false;
  }

  snprintf(path, size, "%s%s", loader->directory, file);
  return jz_source_read(source, path);
}

/* Returns NULL after an error. `disk` can be NULL */
static jz_module*
jz_module_load(jz_module_loader* loader,
               jz_name name,
               const jz_manifest* manifest,
               const char* file,
               const char* disk,
               const char* input);

/* Returns false after an error. It is NULL when there is no such package */
static bool
jz_module_find_installed(jz_module_loader* loader,
                         const jz_token* token,
                         const jz_manifest** out)
{
  jz_manifest* manifest = *loader->manifests;
  while (manifest && manifest->name.id != token->ident.id) {
    manifest = manifest->next;
  }

  if (!manifest && loader->directories) {
    char* text = jz_arena_alloc(loader->names, token->ident.length + 1);
    if (!text) {
      jz_report_out_of_memory(loader->reporter);
      return false;
    }

    memcpy(text, token->ident.start, token->ident.length);
    text[token->ident.length] = 0;
    jz_name name = {text, token->ident.id};
    if (!jz_manifest_find(loader->directories, name, loader->names,
                          loader->reporter, &manifest)) {
      return false;
    }
    if (manifest) {
      manifest->next = *loader->manifests;
      *loader->manifests = manifest;
    }
  }

  *out = manifest;
  return true;
}

/* Whether a package can import another one, which is NULL if nobody has it */
static bool
jz_module_check_dependency(jz_module_loader* loader,
                           const jz_manifest* manifest,
                           const jz_token* token,
                           const jz_manifest* installed)
{
  const jz_dependency* needed =
    jz_manifest_dependency(manifest, token->ident.id);
  if (!needed && !installed) {
    return true;
  }

  if (!needed) {
    jz_report_mistake(loader->reporter, token->file, token->line, token->column,
                      "The package `%s` needs `%s` in the `dependencies` of "
                      "its jazz.json",
                      manifest->name.text, installed->name.text);
  } else if (!installed) {
    jz_report_mistake(loader->reporter, token->file, token->line, token->column,
                      "The package `%s` needs `%s` %s, which isn't installed",
                      manifest->name.text, needed->name.text,
                      needed->version.text);
  } else if (!jz_version_fits(&installed->version, &needed->version)) {
    jz_report_mistake(loader->reporter,
                      token->file,
                      token->line,
                      token->column,
                      "The package `%s` needs `%s` %s, but %s has %s",
                      manifest->name.text,
                      needed->name.text,
                      needed->version.text,
                      installed->directory,
                      installed->version.text);
  } else {
    return true;
  }

  return false;
}

/* The name as in the script, and the file that the loader gets for it */
typedef struct
{
  const jz_token* token;
  jz_name name;
  const char* file;
} jz_module_path;

/*
 * The file is only for installed packages, and otherwise NULL. A module that is
 * still loading is part of an import cycle.
 */
static jz_module*
jz_module_find_loaded(const jz_module_loader* loader,
                      jz_id name,
                      const char* file)
{
  jz_module* const lists[] = {*loader->modules, loader->loading};
  for (size_t i = 0; i < jz_countof(lists); ++i) {
    for (jz_module* module = lists[i]; module; module = module->next) {
      if (file ? module->manifest && strcmp(module->file, file) == 0
               : !module->manifest && module->name.id == name) {
        return module;
      }
    }
  }

  return NULL;
}

/* Returns false after an error. The module is NULL when there is no such file */
static bool
jz_module_import_file(jz_module_loader* loader,
                      const jz_module_path* path,
                      jz_module** out)
{
  *out = jz_module_find_loaded(loader, path->name.id, NULL);
  if (*out) {
    return true;
  }

  jz_source source;
  if (!jz_module_read(loader, path->file, &source)) {
    return true;
  }

  *out = jz_module_load(loader, path->name, NULL, path->file, source.path,
                        source.text);
  return *out != NULL;
}

/* Loads all files of the package, and returns the first one */
static jz_module*
jz_module_import_installed(jz_module_loader* loader,
                           const jz_manifest* manifest)
{
  jz_module* first = NULL;
  bool ok = true;
  const jz_manifest_file* file = manifest->files;
  for (; file; file = file->next) {
    jz_module* module =
      jz_module_find_loaded(loader, manifest->name.id, file->path);
    if (!module) {
      const char* input =
        jz_loader_read((jz_loader){0}, loader->arena, file->path, NULL);
      if (input) {
        module = jz_module_load(loader, manifest->name, manifest, file->path,
                                file->path, input);
      } else {
        jz_report_mistake(loader->reporter, file->path, 0, 0,
                          "Can't read %s, which is in the jazz.json of `%s`",
                          file->path, manifest->name.text);
      }
    }
    ok &= module != NULL;
    first = first ? first : module;
  }

  return ok ? first : NULL;
}

static jz_module*
jz_module_import(jz_module_loader* loader,
                 const jz_ast_node* node,
                 const jz_manifest* from)
{
  const jz_ast_node* names = node->children.first->next;
  const char* text = jz_module_join(loader->names, names, '.', "");
  const jz_module_path path = {
    .token = names->children.first->token,
    .name = {text, text ? jz_id_of(text) : 0},
    .file = jz_module_join(loader->names, names, '/', JZ_MODULE_EXTENSION),
  };
  if (!text || !path.file) {
    jz_report_out_of_memory(loader->reporter);
    return NULL;
  }
  if (!jz_module_add_name(loader, path.token, text, strlen(text),
                          path.name.id)) {
    return NULL;
  }

  /* Packages can't replace the library */
  bool is_library = jz_module_is_library(path.token->ident.id);
  jz_module* module = NULL;
  if ((!from || is_library) && !jz_module_import_file(loader, &path, &module)) {
    return NULL;
  }

  if (is_library) {
    const jz_manifest* installed;
    if (!jz_module_find_installed(loader, path.token, &installed)) {
      return NULL;
    }
    if (installed) {
      jz_report_mistake(loader->reporter, path.token->file, path.token->line,
                        path.token->column,
                        "The package in %s needs another name, because `%s` "
                        "belongs to the library",
                        installed->directory, installed->name.text);
      return NULL;
    }
  } else if (!module) {
    const jz_manifest* installed;
    if (from && from->name.id == path.token->ident.id) {
      installed = from;
    } else if (!jz_module_find_installed(loader, path.token, &installed)
               || (from
                   && !jz_module_check_dependency(loader, from, path.token,
                                                  installed))) {
      return NULL;
    }

    if (installed && names->children.first->next) {
      jz_report_mistake(loader->reporter, path.token->file, path.token->line,
                        path.token->column,
                        "A package is imported as a whole, with `import %s;`",
                        installed->name.text);
      return NULL;
    }
    if (installed) {
      return jz_module_import_installed(loader, installed);
    }
    if (from && !jz_module_import_file(loader, &path, &module)) {
      return NULL;
    }
  }

  if (!module) {
    jz_report_mistake(loader->reporter, path.token->file, path.token->line,
                      path.token->column,
                      loader->directories && !is_library
                        ? "Can't read the module `%s` from %s, and no package "
                          "is called `%.*s`"
                        : "Can't read the module `%s` from %s",
                      text, path.file, (int)path.token->ident.length,
                      path.token->ident.start);
  }
  return module;
}

static bool
jz_module_add_import(jz_module_loader* loader,
                     jz_module* module,
                     const jz_module* imported)
{
  jz_import* import = jz_arena_alloc(loader->arena, sizeof(*import));
  if (!import) {
    jz_report_out_of_memory(loader->reporter);
    return false;
  }

  *import = (jz_import){.module = imported, .next = module->imports};
  module->imports = import;
  return true;
}

/* Remembers where a debugger finds the file */
static bool
jz_module_add_file(jz_module_loader* loader, const char* name, const char* disk)
{
  if (!loader->files || !name) {
    return true;
  }

  char full[4096];
  const char* path = disk ? disk : name;
  if (jz_system_absolute(path, full, sizeof(full))) {
    path = full;
  }

  size_t size = strlen(path) + 1;
  jz_program_file* file = jz_arena_alloc(loader->names, sizeof(*file));
  char* copy = jz_arena_alloc(loader->names, size);
  if (!file || !copy) {
    return false;
  }

  memcpy(copy, path, size);
  *file = (jz_program_file){name, copy, *loader->files};
  *loader->files = file;
  return true;
}

static jz_module*
jz_module_load(jz_module_loader* loader,
               jz_name name,
               const jz_manifest* manifest,
               const char* file,
               const char* disk,
               const char* input)
{
  jz_module* module = jz_arena_alloc(loader->arena, sizeof(*module));
  if (!module || !jz_module_add_file(loader, file, disk)) {
    jz_report_out_of_memory(loader->reporter);
    return NULL;
  }

  *module = (jz_module){
    .name = name,
    .file = file,
    .manifest = manifest,
    .next = loader->loading,
  };
  loader->loading = module;

  jz_syntax_error error;
  bool ok = jz_tokenize(&module->tokens, input, file, &error);
  if (ok) {
    module->root = jz_parse(loader->arena, &module->tokens, &error);
    ok = module->root != NULL;
  }
  if (!ok) {
    jz_report_syntax(loader->reporter, file, &error);
  }

  ok = ok && jz_module_add_names(loader, module);
  if (ok) {
    module->package = jz_module_package(loader, module);
    ok = module->package != NULL;
  }

  if (ok) {
    const jz_ast_node* node = module->root->children.first;
    for (; node; node = node->next) {
      if (node->kind == JZ_AST_NODE_RULE && node->rule == JZ_RULE_IMPORT) {
        const jz_module* imported = jz_module_import(loader, node, manifest);
        ok &= imported && imported->package /* Otherwise it failed before */
           && jz_module_add_import(loader, module, imported);
      }
    }
  }

  /* The imports are done, so this module is on top again */
  loader->loading = module->next;
  module->next = NULL;
  *loader->last = module;
  loader->last = &module->next;
  return ok ? module : NULL;
}

static bool
jz_module_add_visible(jz_module_loader* loader,
                      jz_module* module,
                      const jz_module* imported)
{
  const jz_module_list* known = module->visible;
  while (known && known->module != imported) {
    known = known->next;
  }
  if (known) {
    return true;
  }

  jz_module_list* visible = jz_arena_alloc(loader->arena, sizeof(*visible));
  if (!visible) {
    jz_report_out_of_memory(loader->reporter);
    return false;
  }

  *visible = (jz_module_list){imported, module->visible};
  module->visible = visible;

  /* An installed package is always there as a whole */
  const jz_module* other = imported->manifest ? *loader->modules : NULL;
  for (; other; other = other->next) {
    if (other->manifest == imported->manifest
        && !jz_module_add_visible(loader, module, other)) {
      return false;
    }
  }
  return true;
}

bool
jz_modules_load(jz_module** modules,
                jz_manifest** manifests,
                jz_program_file** files,
                jz_loader source_loader,
                const jz_directory* directories,
                jz_reporter* reporter,
                jz_arena* arena,
                jz_arena* names,
                jz_names* known,
                const char* directory,
                const char* file,
                const char* disk,
                const char* input)
{
  *modules = NULL;
  *manifests = NULL;

  jz_module_loader loader = {
    .modules = modules,
    .manifests = manifests,
    .files = files,
    .last = modules,
    .source_loader = source_loader,
    .directories = directories,
    .directory = directory,
    .reporter = reporter,
    .arena = arena,
    .names = names,
    .known = known,
  };
  for (size_t i = 0; i < jz_countof(jz_libraries); ++i) {
    const char* name = jz_libraries[i];
    const jz_known_name* other;
    if (!jz_names_add(known, name, strlen(name), jz_id_of(name), &other)) {
      jz_report_out_of_memory(reporter);
      return false;
    }
  }

  if (!jz_module_load(&loader, (jz_name){0}, NULL, file, disk, input)) {
    return false;
  }

  for (jz_module* module = *modules; module; module = module->next) {
    const jz_import* import = module->imports;
    for (; import; import = import->next) {
      if (!jz_module_add_visible(&loader, module, import->module)) {
        return false;
      }
    }
  }
  return true;
}

void
jz_modules_free(jz_module* modules)
{
  for (; modules; modules = modules->next) {
    jz_token_array_clear(&modules->tokens);
  }
}
