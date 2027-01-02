#include "jz_manifest.h"

#include "jz_native.h"
#include "jz_source.h"
#include "jz_system.h"
#include "jz_utf8.h"

#include <yyjson.h>

#include <string.h>

typedef struct
{
  jz_arena* arena;
  jz_reporter* reporter;
  const char* file;
} jz_manifest_reader;

static bool
jz_version_parse(const char* text, jz_version* out)
{
  *out = (jz_version){.text = text};
  for (int i = 0; i < 3; ++i) {
    const char* start = text;
    for (; *text >= '0' && *text <= '9'; ++text) {
      out->parts[i] = out->parts[i] * 10 + (uint32_t)(*text - '0');
    }

    size_t length = (size_t)(text - start);
    bool has_zero = length > 1 && *start == '0';
    if (length == 0 || length > 9 || has_zero || *text != (i < 2 ? '.' : 0)) {
      return false;
    }
    ++text;
  }

  return true;
}

bool
jz_version_fits(const jz_version* installed, const jz_version* needed)
{
  const uint32_t* a = installed->parts;
  const uint32_t* b = needed->parts;
  return a[0] == b[0]
      && (a[1] == b[1] ? a[2] >= b[2] : a[0] > 0 && a[1] > b[1]);
}

/* Returns NULL after an error */
static const char*
jz_manifest_text(const jz_manifest_reader* reader, yyjson_val* value)
{
  size_t size = yyjson_get_len(value) + 1;
  char* text = jz_arena_alloc(reader->arena, size);
  if (!text) {
    jz_report_out_of_memory(reader->reporter);
    return NULL;
  }

  return memcpy(text, yyjson_get_str(value), size);
}

/* `what` completes the message when the value isn't a version */
static bool
jz_manifest_version(const jz_manifest_reader* reader,
                    yyjson_val* value,
                    const char* what,
                    jz_version* out)
{
  const char* text = NULL;
  if (yyjson_is_str(value)) {
    text = jz_manifest_text(reader, value);
    if (!text) {
      return false;
    }
  }

  if (!text || strlen(text) != yyjson_get_len(value)
      || !jz_version_parse(text, out)) {
    jz_report_mistake(reader->reporter, reader->file, 0, 0,
                      "%s needs a version like \"1.2.0\" for `%s`",
                      reader->file, what);
    return false;
  }

  return true;
}

/*
 * Only what works on every system, and stays in the directory. A letter like
 * `é` can change when an archive is unpacked.
 */
static bool
jz_manifest_is_file(yyjson_val* value)
{
  const char* path = yyjson_get_str(value);
  size_t length = yyjson_get_len(value);
  if (!path || length <= 3 || strcmp(path + length - 3, ".jz") != 0
      || *path == '/' || strstr(path, "..")) {
    return false;
  }

  return strspn(path, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
                      "0123456789_-./")
      == length;
}

static bool
jz_manifest_files(const jz_manifest_reader* reader,
                  yyjson_val* list,
                  jz_manifest* manifest)
{
  size_t index;
  size_t count;
  yyjson_val* item;
  bool ok = yyjson_arr_size(list) > 0;
  yyjson_arr_foreach(list, index, count, item)
  {
    ok &= jz_manifest_is_file(item);
  }
  if (!ok) {
    jz_report_mistake(reader->reporter, reader->file, 0, 0,
                      "%s needs a list of the .jz files in the package, like "
                      "\"files\": [\"%s.jz\"]",
                      reader->file, manifest->name.text);
    return false;
  }

  const jz_manifest_file** last = &manifest->files;
  yyjson_arr_foreach(list, index, count, item)
  {
    size_t size = strlen(manifest->directory) + yyjson_get_len(item) + 2;
    char* path = jz_arena_alloc(reader->arena, size);
    jz_manifest_file* file = jz_arena_alloc(reader->arena, sizeof(*file));
    if (!path || !file) {
      jz_report_out_of_memory(reader->reporter);
      return false;
    }

    jz_utf8_format(path, size, "%s/%s", manifest->directory,
                   yyjson_get_str(item));
    *file = (jz_manifest_file){.path = path};
    *last = file;
    last = &file->next;
  }

  return true;
}

static bool
jz_manifest_dependencies(const jz_manifest_reader* reader,
                         yyjson_val* object,
                         const jz_dependency** out)
{
  if (!object) {
    return true;
  }
  if (!yyjson_is_obj(object)) {
    jz_report_mistake(reader->reporter, reader->file, 0, 0,
                      "`dependencies` in %s must be an object like "
                      "{\"url\": \"1.2.0\"}",
                      reader->file);
    return false;
  }

  size_t index;
  size_t count;
  yyjson_val* key;
  yyjson_val* value;
  yyjson_obj_foreach(object, index, count, key, value)
  {
    const char* name = jz_manifest_text(reader, key);
    jz_dependency* dependency =
      jz_arena_alloc(reader->arena, sizeof(*dependency));
    if (!name) {
      return false;
    }
    if (!dependency) {
      jz_report_out_of_memory(reader->reporter);
      return false;
    }

    *dependency = (jz_dependency){
      .name = {name, jz_id_of(name)},
      .next = *out,
    };
    if (!jz_manifest_version(reader, value, name, &dependency->version)) {
      return false;
    }
    *out = dependency;
  }

  return true;
}

static bool
jz_manifest_libraries(const jz_manifest_reader* reader,
                      yyjson_val* object,
                      jz_manifest* manifest)
{
  if (!object) {
    return true;
  }

  size_t index;
  size_t count;
  size_t size = 1;
  bool ok = yyjson_is_obj(object);
  yyjson_val* key;
  yyjson_val* value;
  yyjson_obj_foreach(object, index, count, key, value)
  {
    size += yyjson_get_len(key) + 2;
    ok &= yyjson_is_str(value);
  }
  if (!ok) {
    jz_report_mistake(reader->reporter, reader->file, 0, 0,
                      "`libraries` in %s must be an object like "
                      "{\"linux-x64\": \"linux-x64/hello.so\"}",
                      reader->file);
    return false;
  }

  yyjson_val* library = yyjson_obj_get(object, jz_native_system());
  char* systems = jz_arena_alloc(reader->arena, size);
  if (library) {
    manifest->library = jz_manifest_text(reader, library);
  }
  if (!systems || (library && !manifest->library)) {
    jz_report_out_of_memory(reader->reporter);
    return false;
  }

  size_t used = 0;
  yyjson_obj_foreach(object, index, count, key, value)
  {
    used += jz_utf8_format(systems + used, size - used, "%s%s",
                           used ? ", " : "", yyjson_get_str(key));
  }
  manifest->systems = used ? systems : NULL;
  return true;
}

static bool
jz_manifest_fill(const jz_manifest_reader* reader,
                 yyjson_val* root,
                 jz_manifest* manifest)
{
  if (!yyjson_is_obj(root)) {
    jz_report_mistake(reader->reporter, reader->file, 0, 0,
                      "%s must be a JSON object", reader->file);
    return false;
  }

  yyjson_val* name = yyjson_obj_get(root, "name");
  if (!yyjson_is_str(name)) {
    jz_report_mistake(reader->reporter, reader->file, 0, 0,
                      "%s needs a `name`", reader->file);
    return false;
  }
  if (!yyjson_equals_str(name, manifest->name.text)) {
    jz_report_mistake(reader->reporter, reader->file, 0, 0,
                      "The package in %s is called `%s` in its jazz.json",
                      manifest->directory, yyjson_get_str(name));
    return false;
  }

  if (!jz_manifest_version(reader, yyjson_obj_get(root, "version"), "version",
                           &manifest->version)
      || !jz_manifest_files(reader, yyjson_obj_get(root, "files"), manifest)
      || !jz_manifest_dependencies(reader,
                                   yyjson_obj_get(root, "dependencies"),
                                   &manifest->dependencies)
      || !jz_manifest_libraries(reader, yyjson_obj_get(root, "libraries"),
                                manifest)) {
    return false;
  }

  return true;
}

static bool
jz_manifest_parse(const jz_manifest_reader* reader,
                  const char* text,
                  jz_manifest* manifest)
{
  size_t length = strlen(text);
  yyjson_read_err error;
  yyjson_doc* document = yyjson_read_opts(
    (char*)text, length, YYJSON_READ_ALLOW_BOM, NULL, &error);
  if (!document) {
    size_t line = 0;
    size_t column = 0;
    size_t character;
    yyjson_locate_pos(text, length, error.pos, &line, &column, &character);
    jz_report_mistake(reader->reporter, reader->file, line, column,
                      "This isn't valid JSON: %s", error.msg);
    return false;
  }

  bool ok = jz_manifest_fill(reader, yyjson_doc_get_root(document), manifest);
  yyjson_doc_free(document);
  return ok;
}

/* Joins the directory, the package and the file in it. NULL without memory */
static char*
jz_manifest_path(jz_arena* arena,
                 const jz_directory* directory,
                 const char* name,
                 const char* file,
                 const char* extension)
{
  size_t size = strlen(directory->path) + strlen(name) + strlen(file)
              + strlen(extension) + 2;
  char* path = jz_arena_alloc(arena, size);
  if (path) {
    jz_utf8_format(path, size, "%s%s%s%s%s", directory->path, name,
                   *file ? "/" : "", file, extension);
  }
  return path;
}

bool
jz_manifest_find(const jz_directory* directories,
                 jz_name name,
                 jz_arena* arena,
                 jz_reporter* reporter,
                 jz_manifest** out)
{
  *out = NULL;
  for (; directories; directories = directories->next) {
    const char* file =
      jz_manifest_path(arena, directories, name.text, "jazz", ".json");
    const char* directory =
      jz_manifest_path(arena, directories, name.text, "", "");
    if (!file || !directory) {
      jz_report_out_of_memory(reporter);
      return false;
    }

    jz_loader disk = {0};
    const char* text = jz_loader_read(disk, arena, file, NULL);
    uint64_t size;
    uint64_t time;
    if (!text && jz_system_stat(directory, &size, &time)) {
      jz_report_mistake(reporter, file, 0, 0,
                        "The package in %s has no jazz.json", directory);
      return false;
    }
    if (!text) {
      continue;
    }

    jz_manifest* manifest = jz_arena_alloc(arena, sizeof(*manifest));
    if (!manifest) {
      jz_report_out_of_memory(reporter);
      return false;
    }

    *manifest = (jz_manifest){.name = name, .directory = directory};
    const jz_manifest_reader reader = {arena, reporter, file};
    if (!jz_manifest_parse(&reader, text, manifest)) {
      return false;
    }
    *out = manifest;
    return true;
  }

  return true;
}

const jz_dependency*
jz_manifest_dependency(const jz_manifest* manifest, jz_id name)
{
  const jz_dependency* dependency = manifest->dependencies;
  while (dependency && dependency->name.id != name) {
    dependency = dependency->next;
  }

  return dependency;
}
