#pragma once

#include <stdbool.h>

int
jz_main(int argc, char** argv, int (*main_fn)(int, char**));

bool
jz_exec(const char* input);
