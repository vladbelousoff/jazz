#pragma once

#include "jz_parser.h"

#include <stdint.h>

enum
{
  JZ_OR = 1 << 0, /* The next step is another choice, and has the flags */
  JZ_OPTIONAL = 1 << 1,
  JZ_REPEATED = 1 << 2,
  JZ_ANY_NAME = 1 << 3,   /* A name that can also be a keyword */
  JZ_BLOCK_ENDS = 1 << 4, /* No separator is needed after a block */
};

/* A step of a rule, which has only one of the first four */
typedef struct
{
  uint8_t rule;
  uint8_t punct;
  uint8_t keyword;
  uint8_t token;
  uint8_t separator; /* For any number of them, it can also come last */
  uint8_t flags;
} jz_grammar_item;

/* The steps of a rule, up to an empty one */
const jz_grammar_item*
jz_grammar_lookup(jz_rule_name name);
