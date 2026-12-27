#pragma once

#include <stdbool.h>
#include <stdio.h>

#include "jz_parser.h"

bool
jz_ast_json_write(FILE* stream, const jz_ast_node* root);
