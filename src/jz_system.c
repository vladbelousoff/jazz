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
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#ifndef __EMSCRIPTEN__
#include <dlfcn.h>
#include <spawn.h>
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

static bool
jz_system_is_directory(const jz_wide_path* path)
{
  DWORD attributes = GetFileAttributesW(path->text);
  return attributes != INVALID_FILE_ATTRIBUTES
      && (attributes & FILE_ATTRIBUTE_DIRECTORY);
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

  return (jz_system_is_directory(&wide) ? _wrmdir(wide.text)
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
      || (errno == EEXIST && jz_system_is_directory(&wide));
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

bool
jz_system_rename(const char* from, const char* to)
{
  jz_wide_path wide_from;
  jz_wide_path wide_to;
  return jz_system_widen(from, &wide_from) && jz_system_widen(to, &wide_to)
      && MoveFileExW(wide_from.text, wide_to.text, MOVEFILE_REPLACE_EXISTING);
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

int
jz_system_run(const char* const* args, const char* output)
{
  jz_wide_path program;
  jz_wide_path file;
  if (!jz_system_find_program(args[0], &program)) {
    errno = ENOENT;
    return -1;
  }

  wchar_t* line = jz_system_join(args);
  SECURITY_ATTRIBUTES inherited = {sizeof(inherited), NULL, TRUE};
  HANDLE log = INVALID_HANDLE_VALUE;
  if (line && jz_system_widen(output, &file)) {
    log = CreateFileW(file.text, GENERIC_WRITE, FILE_SHARE_READ, &inherited,
                      CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
  }

  STARTUPINFOW startup = {
    .cb = sizeof(startup),
    .dwFlags = STARTF_USESTDHANDLES,
    .hStdOutput = log,
    .hStdError = log,
  };
  PROCESS_INFORMATION process;
  DWORD code = (DWORD)-1;
  if (log != INVALID_HANDLE_VALUE
      && CreateProcessW(program.text,
                        line,
                        NULL,
                        NULL,
                        TRUE,
                        CREATE_NO_WINDOW,
                        NULL,
                        NULL,
                        &startup,
                        &process)) {
    WaitForSingleObject(process.hProcess, INFINITE);
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hProcess);
    CloseHandle(process.hThread);
  }
  if (log != INVALID_HANDLE_VALUE) {
    CloseHandle(log);
  }
  free(line);
  errno = EACCES;
  return (int)code;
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

#ifdef __EMSCRIPTEN__

int
jz_system_run(const char* const* args, const char* output)
{
  (void)args;
  (void)output;
  errno = ENOENT;
  return -1;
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

int
jz_system_run(const char* const* args, const char* output)
{
  extern char** environ;
  posix_spawn_file_actions_t actions;
  int error = posix_spawn_file_actions_init(&actions);
  if (error) {
    errno = error;
    return -1;
  }

  pid_t process;
  error = posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null",
                                           O_RDONLY, 0);
  if (!error) {
    error = posix_spawn_file_actions_addopen(
      &actions, STDOUT_FILENO, output, O_CREAT | O_WRONLY | O_TRUNC, 0666);
  }
  if (!error) {
    error = posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO,
                                             STDERR_FILENO);
  }
  if (!error) {
    error = posix_spawnp(&process, args[0], &actions, NULL, (char* const*)args,
                         environ);
  }
  posix_spawn_file_actions_destroy(&actions);
  if (error) {
    errno = error;
    return -1;
  }

  int status;
  while (waitpid(process, &status, 0) < 0) {
    if (errno != EINTR) {
      return -1;
    }
  }
  /* Some systems only notice in the new process that there is no program */
  if (WIFEXITED(status) && WEXITSTATUS(status) == 127) {
    errno = ENOENT;
    return -1;
  }
  return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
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
