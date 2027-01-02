#pragma once

#include "jz.h"
#include "jz_arena.h"
#include "jz_report.h"

#include <stdbool.h>

/* Where packages are installed. The path is empty or ends with a slash */
typedef struct jz_directory
{
  struct jz_directory* next;
  char path[];
} jz_directory;

typedef struct
{
  uint32_t parts[3];
  const char* text;
} jz_version;

typedef struct jz_dependency
{
  jz_name name;
  jz_version version; /* The oldest one that works */
  const struct jz_dependency* next;
} jz_dependency;

/* A file of a package, like "packages/hello/words.jz" */
typedef struct jz_manifest_file
{
  const char* path;
  const struct jz_manifest_file* next;
} jz_manifest_file;

/* What is in the jazz.json of an installed package */
typedef struct jz_manifest
{
  jz_name name;
  const char* directory; /* Like "packages/hello" */
  jz_version version;
  const jz_manifest_file* files; /* At least one */
  const jz_dependency* dependencies;
  const char* library; /* For this system, relative to the directory, or NULL */
  const char* systems; /* All that have a library, or NULL */
  const char* file;    /* The library, once it is loaded */
  bool is_needed;      /* Whether a script uses functions from the library */
  bool is_started;
  struct jz_manifest* next;
} jz_manifest;

/*
 * Looks for a package in the directories. It is NULL when none has it. Returns
 * false after reporting that something is wrong with the package.
 */
bool
jz_manifest_find(const jz_directory* directories,
                 jz_name name,
                 jz_arena* arena,
                 jz_reporter* reporter,
                 jz_manifest** out);

const jz_dependency*
jz_manifest_dependency(const jz_manifest* manifest, jz_id name);

/*
 * Whether an installed version works for somebody who needs the other one. Until
 * 1.0.0, the second number changes when something breaks, and then the first
 */
bool
jz_version_fits(const jz_version* installed, const jz_version* needed);
