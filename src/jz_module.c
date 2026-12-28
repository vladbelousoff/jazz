#include "jz_module.h"

#include "jz_lexer.h"
#include "jz_list.h"
#include "jz_log.h"

#include <stdio.h>
#include <string.h>

#define JZ_MODULE_EXTENSION ".jz"

typedef struct
{
  jz_module** modules;
  jz_module** last;
  jz_module* loading;
  jz_arena* arena;
  jz_arena* names;
} jz_module_loader;

static inline const jz_ast_node*
jz_module_node(const jz_list_entry* entry)
{
  return jz_container_of(entry, jz_ast_node, link);
}

static const char*
jz_module_read(jz_arena* arena, const char* path)
{
  FILE* file = fopen(path, "rb");
  if (!file) {
    return NULL;
  }

  char* text = NULL;
  long end = fseek(file, 0, SEEK_END) == 0 ? ftell(file) : -1;
  if (end >= 0 && fseek(file, 0, SEEK_SET) == 0) {
    size_t size = (size_t)end;
    text = jz_arena_alloc(arena, size + 1);
    if (text && fread(text, 1, size, file) == size) {
      text[size] = 0;
    } else {
      text = NULL;
    }
  }

  fclose(file);
  return text;
}

/* Joins the parts of the path, which has at least one */
static char*
jz_module_join(jz_arena* arena,
               const jz_ast_node* path,
               char separator,
               const char* extension)
{
  size_t size = strlen(extension) + 1;
  const jz_list_entry* entry;
  jz_list_for_each(entry, &path->children) {
    const jz_ast_node* part = jz_module_node(entry);
    if (part->kind == JZ_AST_NODE_RULE) {
      part = jz_module_node(part->children.prev);
    }
    size += part->token->ident.length + 1;
  }

  char* joined = jz_arena_alloc(arena, size);
  if (!joined) {
    return NULL;
  }

  char* out = joined;
  jz_list_for_each(entry, &path->children) {
    const jz_ast_node* part = jz_module_node(entry);
    if (part->kind == JZ_AST_NODE_RULE) {
      part = jz_module_node(part->children.prev);
      *out++ = separator;
    }
    memcpy(out, part->token->ident.start, part->token->ident.length);
    out += part->token->ident.length;
  }

  strcpy(out, extension);
  return joined;
}

static bool
jz_module_is_in(const jz_module* module, const char* name)
{
  while (module && (!module->name || strcmp(module->name, name) != 0)) {
    module = module->next;
  }

  return module != NULL;
}

static bool
jz_module_load(jz_module_loader* loader,
               const char* name,
               const char* file,
               const char* input);

static bool
jz_module_import(jz_module_loader* loader, const jz_ast_node* node)
{
  const jz_ast_node* path = jz_module_node(node->children.prev);
  const jz_token* token = jz_module_node(path->children.next)->token;
  const char* name = jz_module_join(loader->names, path, '.', "");
  const char* file =
    jz_module_join(loader->names, path, '/', JZ_MODULE_EXTENSION);
  if (!name || !file) {
    jz_log(JZ_LOG_ERR, "Out of memory");
    return false;
  }

  /* A module that is still loading is part of an import cycle */
  if (jz_module_is_in(*loader->modules, name)
      || jz_module_is_in(loader->loading, name)) {
    return true;
  }

  const char* input = jz_module_read(loader->arena, file);
  if (!input) {
    char location[JZ_LOCATION_MAX];
    jz_log(JZ_LOG_ERR, "Error at %s: Can't read the module `%s` from %s",
           jz_token_location(token, location, sizeof(location)), name, file);
    return false;
  }

  return jz_module_load(loader, name, file, input);
}

static bool
jz_module_load(jz_module_loader* loader,
               const char* name,
               const char* file,
               const char* input)
{
  jz_module* module = jz_arena_alloc(loader->arena, sizeof(*module));
  if (!module) {
    jz_log(JZ_LOG_ERR, "Out of memory");
    return false;
  }

  *module = (jz_module){
    .name = name,
    .file = file,
    .next = loader->loading,
  };
  loader->loading = module;

  bool ok = jz_tokenize(&module->tokens, input, file);
  if (ok) {
    module->root = jz_parse(loader->arena, &module->tokens);
    ok = module->root != NULL;
  }

  if (ok) {
    const jz_list_entry* entry;
    jz_list_for_each(entry, &module->root->children) {
      const jz_ast_node* node = jz_module_node(entry);
      if (node->kind != JZ_AST_NODE_RULE
          || node->rule != JZ_RULE_DECLARATION) {
        continue;
      }

      node = jz_module_node(node->children.next);
      if (node->rule == JZ_RULE_IMPORT) {
        ok &= jz_module_import(loader, node);
      }
    }
  }

  /* The imports are done, so this module is on top again */
  loader->loading = module->next;
  module->next = NULL;
  *loader->last = module;
  loader->last = &module->next;
  return ok;
}

bool
jz_modules_load(jz_module** modules,
                jz_arena* arena,
                jz_arena* names,
                const char* input)
{
  *modules = NULL;

  jz_module_loader loader = {
    .modules = modules,
    .last = modules,
    .arena = arena,
    .names = names,
  };
  return jz_module_load(&loader, NULL, NULL, input);
}

void
jz_modules_free(jz_module* modules)
{
  for (; modules; modules = modules->next) {
    jz_token_array_clear(&modules->tokens);
  }
}
