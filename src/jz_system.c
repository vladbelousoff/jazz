#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif

#include "jz_system.h"

#include "jz_util.h"

#include <errno.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#include <io.h>
#include <wchar.h>
#include <windows.h>
#else
#include <dirent.h>
#endif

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

#else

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

#endif
