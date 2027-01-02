#ifndef _WIN32
#define _XOPEN_SOURCE 700 /* For realpath */
#endif

#include "jz_system.h"

#include "jz_memory.h"
#include "jz_utf8.h"
#include "jz_util.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#include <io.h>
#include <wchar.h>
#include <windows.h>
#else
#ifdef __APPLE__
#include <crt_externs.h>
#endif
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#ifndef __EMSCRIPTEN__
#include <dlfcn.h>
#include <sys/wait.h>
#endif
#endif

static int
jz_system_read_stream(FILE* stream, char** text, size_t* length)
{
  size_t capacity = 0;
  size_t count = 0;
  char* line = NULL;
  int c;
  while ((c = getc(stream)) != EOF) {
    /* Also for the zero */
    char* grown = jz_grow(line, &capacity, count + 2, 1);
    if (!grown) {
      free(line);
      return ENOMEM;
    }
    line = grown;

    if (c == '\n') {
      count -= count > 0 && line[count - 1] == '\r';
      break;
    }
    line[count++] = (char)c;
  }

  if (c == EOF && ferror(stream)) {
    int error = errno;
    clearerr(stream);
    free(line);
    return error ? error : EIO;
  }

  if (line) {
    line[count] = 0;
  }
  *text = line;
  *length = count;
  return 0;
}

static bool
jz_system_is_special(const char* name)
{
  return strcmp(name, ".") == 0 || strcmp(name, "..") == 0;
}

#ifdef _WIN32

/* Without the wide functions, paths would use the code page of the system */
typedef struct
{
  wchar_t text[4096];
} jz_wide_path;

static bool
jz_system_widen(const char* path, jz_wide_path* out)
{
  if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, out->text,
                           (int)jz_countof(out->text))) {
    errno = GetLastError() == ERROR_INSUFFICIENT_BUFFER ? ENAMETOOLONG : EILSEQ;
    return false;
  }
  return true;
}

bool
jz_system_is_directory(const char* path)
{
  jz_wide_path wide;
  DWORD attributes = jz_system_widen(path, &wide)
                     ? GetFileAttributesW(wide.text)
                     : INVALID_FILE_ATTRIBUTES;
  return attributes != INVALID_FILE_ATTRIBUTES
      && attributes & FILE_ATTRIBUTE_DIRECTORY;
}

/* Other functions would use the code page of the console */
static int
jz_system_read_console(HANDLE console, char** text, size_t* length)
{
  enum
  {
    CHUNK = 256,
  };
  size_t capacity = 0;
  size_t count = 0;
  wchar_t* wide = NULL;
  DWORD read;
  do {
    wchar_t* grown = jz_grow(wide, &capacity, count + CHUNK, sizeof(*wide));
    if (!grown) {
      free(wide);
      return ENOMEM;
    }
    wide = grown;

    if (!ReadConsoleW(console, wide + count, CHUNK, &read, NULL)) {
      free(wide);
      return EIO;
    }
    count += read;
  } while (read > 0 && wide[count - 1] != L'\n');

  /* Ctrl+Z at the start of a line ends the input */
  if (count == 0 || wide[0] == 0x1A) {
    free(wide);
    return 0;
  }

  count -= wide[count - 1] == L'\n';
  count -= count > 0 && wide[count - 1] == L'\r';

  /* One unit of UTF-16 needs up to three bytes */
  char* line = count <= INT_MAX / 3 ? malloc(count * 3 + 1) : NULL;
  if (line) {
    *length = count == 0 ? 0
                         : (size_t)WideCharToMultiByte(
                             CP_UTF8, 0, wide, (int)count, line,
                             (int)count * 3, NULL, NULL);
    line[*length] = 0;
    *text = line;
  }
  free(wide);
  return line ? 0 : ENOMEM;
}

int
jz_system_read_line(char** text, size_t* length)
{
  *text = NULL;
  *length = 0;
  HANDLE console = (HANDLE)_get_osfhandle(_fileno(stdin));
  DWORD mode;
  return GetConsoleMode(console, &mode)
         ? jz_system_read_console(console, text, length)
         : jz_system_read_stream(stdin, text, length);
}

FILE*
jz_system_open(const char* path, const char* mode)
{
  jz_wide_path wide;
  jz_wide_path wide_mode;
  return jz_system_widen(path, &wide) && jz_system_widen(mode, &wide_mode)
         ? _wfopen(wide.text, wide_mode.text)
         : NULL;
}

bool
jz_system_remove(const char* path)
{
  jz_wide_path wide;
  if (!jz_system_widen(path, &wide)) {
    return false;
  }

  return (jz_system_is_directory(path) ? _wrmdir(wide.text)
                                       : _wremove(wide.text))
      == 0;
}

bool
jz_system_create_directory(const char* path)
{
  jz_wide_path wide;
  if (!jz_system_widen(path, &wide)) {
    return false;
  }

  return _wmkdir(wide.text) == 0
      || (errno == EEXIST && jz_system_is_directory(path));
}

bool
jz_system_list(const char* path, jz_system_entry_fn fn, void* user)
{
  jz_wide_path wide;
  if (!jz_system_widen(path, &wide)) {
    return false;
  }

  /* An empty path would become the root */
  size_t length = wcslen(wide.text);
  if (length == 0 || length + 2 >= jz_countof(wide.text)) {
    errno = length ? ENAMETOOLONG : ENOENT;
    return false;
  }
  wcscpy(wide.text + length, L"/*");

  struct _wfinddata_t entry;
  intptr_t search = _wfindfirst(wide.text, &entry);
  if (search == -1) {
    return false;
  }

  bool ok;
  do {
    char name[sizeof(entry.name) / sizeof(*entry.name) * 3];
    ok = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, entry.name, -1,
                             name, (int)sizeof(name), NULL, NULL)
      != 0;
    if (!ok) {
      errno = EILSEQ;
    }
    ok = ok
      && (jz_system_is_special(name)
          || fn(name, (entry.attrib & _A_SUBDIR) != 0, user));
  } while (ok && _wfindnext(search, &entry) == 0);

  /* The search ends with ENOENT */
  int error = !ok || errno != ENOENT ? errno : 0;
  _findclose(search);
  errno = error;
  return !error;
}

bool
jz_system_stat(const char* path, uint64_t* size, uint64_t* time)
{
  jz_wide_path wide;
  WIN32_FILE_ATTRIBUTE_DATA data;
  if (!jz_system_widen(path, &wide)
      || !GetFileAttributesExW(wide.text, GetFileExInfoStandard, &data)) {
    return false;
  }

  *size = (uint64_t)data.nFileSizeHigh << 32 | data.nFileSizeLow;
  *time = (uint64_t)data.ftLastWriteTime.dwHighDateTime << 32
        | data.ftLastWriteTime.dwLowDateTime;
  return true;
}

/* Sets errno when a function of Windows failed */
static bool
jz_system_check(BOOL ok)
{
  if (!ok) {
    DWORD error = GetLastError();
    bool is_missing =
      error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
    errno = is_missing ? ENOENT : EACCES;
  }
  return ok;
}

bool
jz_system_rename(const char* from, const char* to)
{
  jz_wide_path wide_from;
  jz_wide_path wide_to;
  return jz_system_widen(from, &wide_from) && jz_system_widen(to, &wide_to)
      && jz_system_check(MoveFileExW(wide_from.text, wide_to.text,
                                     MOVEFILE_REPLACE_EXISTING));
}

bool
jz_system_absolute(const char* path, char* buffer, size_t size)
{
  jz_wide_path wide;
  jz_wide_path full;
  if (!jz_system_widen(path, &wide)) {
    return false;
  }

  DWORD length = GetFullPathNameW(wide.text, (DWORD)jz_countof(full.text),
                                  full.text, NULL);
  return length > 0 && length < jz_countof(full.text)
      && WideCharToMultiByte(CP_UTF8,
                             0,
                             full.text,
                             -1,
                             buffer, (int)size,
                             NULL,
                             NULL)
           > 0;
}

bool
jz_system_cache_directory(char* buffer, size_t size)
{
  jz_wide_path wide;
  DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", wide.text,
                                         (DWORD)jz_countof(wide.text));
  return length > 0 && length < jz_countof(wide.text)
      && WideCharToMultiByte(CP_UTF8, 0, wide.text, -1, buffer, (int)size, NULL,
                             NULL)
           > 0;
}

intptr_t
jz_system_lock(const char* path)
{
  jz_wide_path wide;
  if (!jz_system_widen(path, &wide)) {
    return -1;
  }

  for (;;) {
    HANDLE file = CreateFileW(wide.text, GENERIC_WRITE, 0, NULL, OPEN_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    if (file != INVALID_HANDLE_VALUE) {
      return (intptr_t)file;
    }
    if (GetLastError() != ERROR_SHARING_VIOLATION) {
      errno = EACCES;
      return -1;
    }
    Sleep(50);
  }
}

void
jz_system_unlock(intptr_t lock)
{
  CloseHandle((HANDLE)lock);
}

bool
jz_system_copy_file(const char* from, const char* to)
{
  jz_wide_path wide_from;
  jz_wide_path wide_to;
  return jz_system_widen(from, &wide_from) && jz_system_widen(to, &wide_to)
      && jz_system_check(CopyFileW(wide_from.text, wide_to.text, FALSE));
}

FILE*
jz_system_open_temporary(void)
{
  wchar_t directory[MAX_PATH + 1];
  wchar_t path[MAX_PATH];
  if (!GetTempPathW((DWORD)jz_countof(directory), directory)
      || !GetTempFileNameW(directory, L"jz", 0, path)) {
    errno = EACCES;
    return NULL;
  }
  return _wfopen(path, L"w+bTD"); /* D deletes it at the end */
}

/* Only looks in PATH, and not in the working directory like Windows does */
static bool
jz_system_find_program(const char* name, jz_wide_path* out)
{
  jz_wide_path wide;
  DWORD size = GetEnvironmentVariableW(L"PATH", NULL, 0);
  wchar_t* path = size ? malloc(size * sizeof(*path)) : NULL;
  bool ok = path && jz_system_widen(name, &wide)
         && GetEnvironmentVariableW(L"PATH", path, size) < size;
  if (ok) {
    DWORD length = SearchPathW(path, wide.text, L".exe",
                               (DWORD)jz_countof(out->text), out->text, NULL);
    ok = length > 0 && length < jz_countof(out->text);
  }
  free(path);
  return ok;
}

/* Joins the arguments in the way that programs split them again */
static wchar_t*
jz_system_join(const char* const* args)
{
  size_t size = 1;
  for (const char* const* arg = args; *arg; ++arg) {
    size += strlen(*arg) * 2 + 3;
  }

  char* joined = malloc(size);
  wchar_t* wide = malloc(size * sizeof(*wide));
  if (joined && wide) {
    char* out = joined;
    for (const char* const* arg = args; *arg; ++arg) {
      *out++ = '"';
      size_t slashes = 0;
      for (const char* c = *arg; *c; ++c) {
        if (*c == '"') {
          memset(out, '\\', slashes + 1);
          out += slashes + 1;
        }
        slashes = *c == '\\' ? slashes + 1 : 0;
        *out++ = *c;
      }
      memset(out, '\\', slashes);
      out += slashes;
      *out++ = '"';
      *out++ = ' ';
    }
    *out = 0;
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, joined, -1, wide,
                             (int)size)) {
      wide[0] = 0;
    }
  } else {
    free(wide);
    wide = NULL;
  }
  free(joined);
  return wide;
}

static bool
jz_system_same_variable(const wchar_t* a, const wchar_t* b)
{
  size_t length = wcscspn(a + 1, L"=") + 1; /* Some names start with one */
  return wcscspn(b + 1, L"=") + 1 == length && _wcsnicmp(a, b, length) == 0;
}

/* All variables of this process with the changes. Returns NULL after an error */
static wchar_t*
jz_system_environment(const char* const* changes)
{
  wchar_t* old = GetEnvironmentStringsW();
  size_t size = 2;
  for (const wchar_t* item = old; item && *item; item += wcslen(item) + 1) {
    size += wcslen(item) + 1;
  }
  for (const char* const* change = changes; *change; ++change) {
    size += strlen(*change) + 1;
  }

  wchar_t* block = old ? malloc(size * sizeof(*block)) : NULL;
  size_t used = 0;
  for (; block && *changes; ++changes) {
    int length = MultiByteToWideChar(CP_UTF8, 0, *changes, -1, block + used,
                                     (int)(size - used));
    used += (size_t)length;
  }
  size_t changed = used;
  for (const wchar_t* item = old; block && *item; item += wcslen(item) + 1) {
    bool is_changed = false;
    for (size_t i = 0; i < changed; i += wcslen(block + i) + 1) {
      is_changed |= jz_system_same_variable(block + i, item);
    }
    if (!is_changed) {
      wcscpy(block + used, item);
      used += wcslen(item) + 1;
    }
  }
  if (block) {
    block[used] = 0;
    block[used + 1] = 0;
  }
  if (old) {
    FreeEnvironmentStringsW(old);
  }
  return block;
}

bool
jz_system_list_variables(jz_system_variable_fn fn, void* user)
{
  wchar_t* all = GetEnvironmentStringsW();
  bool ok = all != NULL;
  for (const wchar_t* item = all; ok && *item; item += wcslen(item) + 1) {
    /* Windows hides the working directory of each drive in names like `=C:` */
    if (*item == L'=') {
      continue;
    }

    size_t size = wcslen(item) * 3 + 1;
    char* text = malloc(size);
    ok = text
      && (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, item, -1, text,
                               (int)size, NULL, NULL)
          || fn(text, user));
    free(text);
  }
  if (all) {
    FreeEnvironmentStringsW(all);
  }
  return ok;
}

static HANDLE
jz_system_handle(FILE* file)
{
  HANDLE handle = (HANDLE)_get_osfhandle(_fileno(file));
  SetHandleInformation(handle, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
  return handle;
}

bool
jz_system_run(const jz_system_command* command, int* code)
{
  static const char* const no_changes[] = {NULL};
  jz_wide_path program;
  jz_wide_path directory;
  if (!jz_system_find_program(command->args[0], &program)) {
    errno = ENOENT;
    return false;
  }
  if (command->directory
      && !jz_system_widen(command->directory, &directory)) {
    return false;
  }

  FILE* nothing = command->input ? NULL : _wfopen(L"NUL", L"rb");
  wchar_t* line = jz_system_join(command->args);
  wchar_t* environment = jz_system_environment(
    command->environment ? command->environment : no_changes);
  bool ok = false;
  if (line && environment && (command->input || nothing)) {
    STARTUPINFOW startup = {
      .cb = sizeof(startup),
      .dwFlags = STARTF_USESTDHANDLES,
      .hStdInput = jz_system_handle(nothing ? nothing : command->input),
      .hStdOutput = jz_system_handle(command->output),
      .hStdError = jz_system_handle(command->errors),
    };
    PROCESS_INFORMATION process;
    ok = CreateProcessW(program.text,
                        line,
                        NULL,
                        NULL,
                        TRUE,
                        CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
                        environment,
                        command->directory ? directory.text : NULL,
                        &startup,
                        &process);
    if (ok) {
      DWORD result = 1;
      WaitForSingleObject(process.hProcess, INFINITE);
      GetExitCodeProcess(process.hProcess, &result);
      CloseHandle(process.hProcess);
      CloseHandle(process.hThread);
      *code = (int)result;
    }
  }

  free(environment);
  free(line);
  if (nothing) {
    fclose(nothing);
  }
  errno = EACCES;
  return ok;
}

static void
jz_system_load_error(char* message, size_t size)
{
  DWORD error = GetLastError();
  wchar_t wide[256];
  DWORD length = FormatMessageW(
    FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, error, 0,
    wide, (DWORD)jz_countof(wide), NULL);
  while (length > 0 && wide[length - 1] <= L' ') {
    wide[--length] = 0;
  }
  char text[jz_countof(wide) * 3];
  if (length == 0
      || !WideCharToMultiByte(CP_UTF8, 0, wide, -1, text, (int)sizeof(text),
                              NULL, NULL)) {
    jz_utf8_format(text, sizeof(text), "Error %lu", error);
  }
  jz_utf8_format(message, size, "%s", text);
}

jz_system_fn
jz_system_load(const char* path, const char* symbol, char* message, size_t size)
{
  /* Other libraries come from the same directory or from the system */
  char full[sizeof(jz_wide_path)];
  jz_wide_path wide;
  if (!jz_system_absolute(path, full, sizeof(full))
      || !jz_system_widen(full, &wide)) {
    jz_utf8_format(message, size, "The path is too long");
    return NULL;
  }

  HMODULE library = LoadLibraryExW(wide.text, NULL,
                                   LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR
                                     | LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (!library) {
    jz_system_load_error(message, size);
    return NULL;
  }
  return (jz_system_fn)GetProcAddress(library, symbol);
}

#else

int
jz_system_read_line(char** text, size_t* length)
{
  *text = NULL;
  *length = 0;
  return jz_system_read_stream(stdin, text, length);
}

FILE*
jz_system_open(const char* path, const char* mode)
{
  return fopen(path, mode);
}

bool
jz_system_remove(const char* path)
{
  return remove(path) == 0;
}

bool
jz_system_create_directory(const char* path)
{
  if (mkdir(path, 0777) == 0) {
    return true;
  }

  int error = errno;
  struct stat info;
  if (error == EEXIST && stat(path, &info) == 0 && S_ISDIR(info.st_mode)) {
    return true;
  }

  errno = error;
  return false;
}

bool
jz_system_list(const char* path, jz_system_entry_fn fn, void* user)
{
  DIR* directory = opendir(path);
  if (!directory) {
    return false;
  }

  int error = 0;
  while (!error) {
    /* Only errno tells an error from the end */
    errno = 0;
    const struct dirent* entry = readdir(directory);
    if (!entry) {
      error = errno;
      break;
    }
    if (jz_system_is_special(entry->d_name)) {
      continue;
    }

    /* This fails for a broken link, which is no directory */
    struct stat info;
    bool is_directory = fstatat(dirfd(directory), entry->d_name, &info, 0) == 0
                     && S_ISDIR(info.st_mode);
    if (!fn(entry->d_name, is_directory, user)) {
      error = errno;
    }
  }

  closedir(directory);
  errno = error;
  return !error;
}

bool
jz_system_is_directory(const char* path)
{
  struct stat info;
  return stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

bool
jz_system_stat(const char* path, uint64_t* size, uint64_t* time)
{
  struct stat info;
  if (stat(path, &info) != 0) {
    return false;
  }

#ifdef __APPLE__
  uint64_t nanoseconds = (uint64_t)info.st_mtimensec;
#else
  uint64_t nanoseconds = (uint64_t)info.st_mtim.tv_nsec;
#endif
  *size = (uint64_t)info.st_size;
  *time = (uint64_t)info.st_mtime * 1000000000 + nanoseconds;
  return true;
}

bool
jz_system_rename(const char* from, const char* to)
{
  return rename(from, to) == 0;
}

bool
jz_system_copy_file(const char* from, const char* to)
{
  struct stat info;
  struct stat other;
  int input = open(from, O_RDONLY | O_CLOEXEC);
  if (input < 0 || fstat(input, &info) != 0) {
    int error = errno;
    close(input);
    errno = error;
    return false;
  }

  int error = 0;
  int output = -1;
  if (stat(to, &other) == 0 && other.st_dev == info.st_dev
      && other.st_ino == info.st_ino) {
    error = EINVAL; /* Opening it would empty the file */
  } else {
    output = open(to, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC,
                  info.st_mode & 0777);
    error = output < 0 ? errno : 0;
  }

  char buffer[65536];
  ssize_t count = 1;
  while (!error && count > 0) {
    count = read(input, buffer, sizeof(buffer));
    if (count < 0) {
      error = errno;
    }
    for (ssize_t done = 0; !error && done < count;) {
      ssize_t written = write(output, buffer + done, (size_t)(count - done));
      if (written < 0) {
        error = errno;
      } else {
        done += written;
      }
    }
  }

#ifdef __APPLE__
  const struct timespec times[] = {info.st_atimespec, info.st_mtimespec};
#else
  const struct timespec times[] = {info.st_atim, info.st_mtim};
#endif
  if (!error && futimens(output, times) != 0) {
    error = errno;
  }
  if (output >= 0 && close(output) != 0 && !error) {
    error = errno;
  }
  close(input);
  errno = error;
  return !error;
}

FILE*
jz_system_open_temporary(void)
{
  return tmpfile();
}

bool
jz_system_absolute(const char* path, char* buffer, size_t size)
{
  char* full = realpath(path, NULL);
  bool ok = full && strlen(full) < size;
  if (ok) {
    strcpy(buffer, full);
  }
  free(full);
  return ok;
}

bool
jz_system_cache_directory(char* buffer, size_t size)
{
#ifdef __APPLE__
  const char* cache = NULL;
  const char* inside = "/Library/Caches";
#else
  const char* cache = getenv("XDG_CACHE_HOME");
  const char* inside = "/.cache";
#endif
  if (cache && *cache == '/') {
    inside = "";
  } else {
    cache = getenv("HOME");
  }
  return cache && *cache == '/'
      && (size_t)snprintf(buffer, size, "%s%s", cache, inside) < size;
}

intptr_t
jz_system_lock(const char* path)
{
  int file = open(path, O_CREAT | O_RDWR | O_CLOEXEC, 0666);
  struct flock lock = {.l_type = F_WRLCK, .l_whence = SEEK_SET};
  while (file >= 0 && fcntl(file, F_SETLKW, &lock) != 0) {
    if (errno != EINTR) {
      int error = errno;
      close(file);
      errno = error;
      return -1;
    }
  }

  return file;
}

void
jz_system_unlock(intptr_t lock)
{
  close((int)lock);
}

#ifdef __APPLE__ /* Libraries don't have the variable there */
#define environ (*_NSGetEnviron())
#else
extern char** environ;
#endif

bool
jz_system_list_variables(jz_system_variable_fn fn, void* user)
{
  bool ok = true;
  for (char** item = environ; ok && item && *item; ++item) {
    ok = fn(*item, user);
  }
  return ok;
}

#ifdef __EMSCRIPTEN__

bool
jz_system_run(const jz_system_command* command, int* code)
{
  (void)command;
  (void)code;
  errno = ENOSYS;
  return false;
}

jz_system_fn
jz_system_load(const char* path, const char* symbol, char* message, size_t size)
{
  (void)path;
  (void)symbol;
  jz_utf8_format(message, size, "A browser can't load libraries");
  return NULL;
}

#else

static bool
jz_system_is_changed(const char* variable, const char* const* changes)
{
  size_t length = strcspn(variable, "=") + 1;
  while (*changes && strncmp(*changes, variable, length) != 0) {
    ++changes;
  }
  return *changes != NULL;
}

/* All variables of this process with the changes. Returns NULL after an error */
static char**
jz_system_environment(const char* const* changes)
{
  size_t count = 1;
  for (char** item = environ; *item; ++item) {
    ++count;
  }
  for (const char* const* change = changes; *change; ++change) {
    ++count;
  }

  char** all = malloc(count * sizeof(*all));
  size_t used = 0;
  for (char** item = environ; all && *item; ++item) {
    if (!jz_system_is_changed(*item, changes)) {
      all[used++] = *item;
    }
  }
  for (; all && *changes; ++changes) {
    all[used++] = (char*)*changes;
  }
  if (all) {
    all[used] = NULL;
  }
  return all;
}

/* In the new process, which can only tell the other one about an error */
static _Noreturn void
jz_system_start(const jz_system_command* command,
                const char* program,
                char** environment,
                int failed)
{
  int input = command->input ? fileno(command->input)
                             : open("/dev/null", O_RDONLY);
  if (input >= 0 && dup2(input, STDIN_FILENO) >= 0
      && dup2(fileno(command->output), STDOUT_FILENO) >= 0
      && dup2(fileno(command->errors), STDERR_FILENO) >= 0
      && (!command->directory || chdir(command->directory) == 0)) {
    environ = environment;
    execvp(program, (char* const*)command->args);
  }

  int error = errno;
  ssize_t written = write(failed, &error, sizeof(error));
  _exit(written == sizeof(error) ? 127 : 126);
}

static bool
jz_system_wait(pid_t process, int* code)
{
  int status;
  while (waitpid(process, &status, 0) < 0) {
    if (errno != EINTR) {
      return false;
    }
  }

  /* Like a shell, for a program that crashed */
  *code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
  return true;
}

bool
jz_system_run(const jz_system_command* command, int* code)
{
  static const char* const no_changes[] = {NULL};

  /* The path still starts here when the program runs somewhere else */
  char full[PATH_MAX];
  const char* program = command->args[0];
  if (*program != '/' && strchr(program, '/')) {
    if (!getcwd(full, sizeof(full))) {
      return false;
    }
    size_t length = strlen(full);
    if ((size_t)snprintf(full + length, sizeof(full) - length, "/%s", program)
        >= sizeof(full) - length) {
      errno = ENAMETOOLONG;
      return false;
    }
    program = full;
  }

  char** environment = jz_system_environment(
    command->environment ? command->environment : no_changes);
  int failed[2];
  if (!environment || pipe(failed) != 0) {
    free(environment);
    return false;
  }

  /* It closes when the program starts */
  fcntl(failed[0], F_SETFD, FD_CLOEXEC);
  fcntl(failed[1], F_SETFD, FD_CLOEXEC);
  pid_t process = fork();
  if (process == 0) {
    jz_system_start(command, program, environment, failed[1]);
  }

  int error = process < 0 ? errno : 0;
  close(failed[1]);
  if (process > 0) {
    ssize_t count;
    do {
      count = read(failed[0], &error, sizeof(error));
    } while (count < 0 && errno == EINTR);
    if (!jz_system_wait(process, code) && !error) {
      error = errno;
    }
  }
  close(failed[0]);
  free(environment);
  errno = error;
  return !error;
}

jz_system_fn
jz_system_load(const char* path, const char* symbol, char* message, size_t size)
{
  void* library = dlopen(path, RTLD_NOW | RTLD_LOCAL);
  if (!library) {
    const char* error = dlerror();
    jz_utf8_format(message, size, "%s", error ? error : "Unknown error");
    return NULL;
  }
  return (jz_system_fn)dlsym(library, symbol);
}

#endif

#endif
