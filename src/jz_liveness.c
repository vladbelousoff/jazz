#include "jz_liveness.h"

#include <stdlib.h>
#include <string.h>

/*
 * What a struct costs in each form, counted in simple instructions. To box it
 * takes an allocation. Reading a boxed one takes an instruction more than
 * reading registers.
 */
#define JZ_BOX_COST  16
#define JZ_READ_COST 1

/* How often a loop is expected to run, and where nested ones stop to count */
#define JZ_LOOP_WEIGHT     8
#define JZ_LOOP_WEIGHT_MAX (1 << 18)

/* The most items that an array in registers can have */
#define JZ_ARRAY_SPREAD_MAX 16

/* The set of locals that are still needed, one bit for each */
typedef uint64_t* jz_live_set;

typedef struct jz_live_loop
{
  jz_live_set at_break;
  jz_live_set at_continue;
  struct jz_live_loop* parent;
} jz_live_loop;

/* A struct update whose values are being visited */
typedef struct jz_live_update
{
  const jz_expr* expr;
  bool is_used; /* Something later needs the whole struct */
  uint64_t is_field_used[4];
  struct jz_live_update* parent;
} jz_live_update;

typedef struct
{
  jz_live_set live;
  size_t width;      /* Words in a set */
  jz_live_set spare; /* The next unused set */
  uint32_t local_count;
  size_t depth;
  size_t max_depth;
  bool marking;
  int64_t weight; /* How often this place is expected to run */
  jz_live_loop* loop;
  jz_live_update* update;
  const jz_type* result;
  const jz_expr* spread; /* A new struct that goes to registers */
  bool has_changed;      /* A local doesn't have the form of its type */
} jz_liveness;

bool
jz_comes_flat(const jz_expr* expr)
{
  if (!jz_type_can_spread(expr->type)) {
    return false;
  }

  switch (expr->kind) {
    case JZ_EXPR_LOCAL:
    case JZ_EXPR_GLOBAL: /* An optional one that can't be null here is boxed */
      return jz_variable_is_flat(expr->variable);
    case JZ_EXPR_FIELD: /* The same goes for an optional field */
      return expr->type == jz_declared_type(expr)
          && jz_comes_flat(expr->field.object);
    case JZ_EXPR_INDEX:
      return false;
    case JZ_EXPR_CALL:
      return jz_type_is_flat(expr->type) && jz_is_direct_call(expr);
    default:
      return jz_type_is_flat(expr->type);
  }
}

bool
jz_array_can_spread(const jz_expr* expr)
{
  if (expr->kind != JZ_EXPR_ARRAY || expr->type->kind != JZ_TYPE_ARRAY) {
    return false;
  }

  size_t count = expr->collection.item_count;
  const jz_type* element = expr->type->element;
  if (count == 0 || count > JZ_ARRAY_SPREAD_MAX
      || element->kind == JZ_TYPE_STRUCT || jz_type_is_counted(element)) {
    return false;
  }

  for (size_t i = 0; i < count; ++i) {
    if (expr->collection.items[i].spread) {
      return false;
    }
  }

  return true;
}

bool
jz_is_builtin_call(const jz_expr* expr, const char* host_name)
{
  return expr->kind == JZ_EXPR_CALL && expr->call.function
      && expr->call.function->external
      && strcmp(expr->call.function->host_name, host_name) == 0;
}

bool
jz_is_array_length(const jz_expr* expr)
{
  return jz_is_builtin_call(expr, ".length")
      && expr->call.args[0].value->type->kind == JZ_TYPE_ARRAY;
}

static void
jz_live_copy(const jz_liveness* liveness, jz_live_set to, jz_live_set from)
{
  memcpy(to, from, liveness->width * sizeof(*to));
}

static void
jz_live_merge(const jz_liveness* liveness, jz_live_set to, jz_live_set from)
{
  for (size_t i = 0; i < liveness->width; ++i) {
    to[i] |= from[i];
  }
}

static jz_live_set
jz_live_save(jz_liveness* liveness)
{
  jz_live_set saved = liveness->spare;
  liveness->spare += liveness->width;
  jz_live_copy(liveness, saved, liveness->live);
  return saved;
}

static void
jz_live_end(jz_liveness* liveness, const jz_variable* local)
{
  liveness->live[local->index / 64] &= ~((uint64_t)1 << local->index % 64);
}

/* To copy a field into an object or out of it costs as much as to read it */
static int64_t
jz_copy_cost(const jz_type* type)
{
  return jz_type_can_spread(type)
         ? (int64_t)type->struct_info->width * JZ_READ_COST
         : 0;
}

static void
jz_live_use(jz_liveness* liveness, jz_expr* expr)
{
  uint64_t* word = &liveness->live[expr->variable->index / 64];
  uint64_t bit = (uint64_t)1 << expr->variable->index % 64;
  if (liveness->marking) {
    expr->is_last_use = !(*word & bit);
    expr->variable->box_gain -= liveness->weight * JZ_READ_COST;
  }
  *word |= bit;
}

/* Everything is visited in the opposite order of its evaluation */
static void
jz_live_expr(jz_liveness* liveness, jz_expr* expr);

/* The value is an array, or something else that has items */
static void
jz_live_items(jz_liveness* liveness, jz_expr* expr)
{
  if (jz_local_array(expr)) {
    jz_live_use(liveness, expr);
  } else {
    jz_live_expr(liveness, expr);
  }
}

/* What it saves if the local that gets the value is boxed */
static int64_t
jz_live_source_gain(const jz_variable* local, const jz_expr* value)
{
  if (jz_comes_flat(value)) {
    return -JZ_BOX_COST;
  }
  if (value->kind != JZ_EXPR_STRUCT) {
    return jz_copy_cost(local->type);
  }

  /*
   * An update that changes the local itself needs no allocation in any form.
   * For a boxed one, this balances what its base gets for that. Another update
   * can also change its base, but only if nothing outside needs the object.
   */
  const jz_expr* base = value->structure.base;
  bool is_own = jz_is_deferred_update(value) && base->variable == local;
  if (is_own) {
    return jz_variable_is_flat(local) ? 0 : -JZ_BOX_COST;
  }
  return base ? -JZ_BOX_COST / 2 : -JZ_BOX_COST;
}

/*
 * Ends a local where it is declared. All of its uses come later, and were
 * visited before, so this is the place to choose its form.
 */
static void
jz_live_declare(jz_liveness* liveness, jz_variable* local, int64_t source_gain)
{
  jz_live_end(liveness, local);
  if (!liveness->marking || !jz_type_can_spread(local->type)) {
    return;
  }

  int64_t gain = local->box_gain + liveness->weight * source_gain;
  local->box_gain = 0;
  local->flags &= (uint8_t)~(JZ_VARIABLE_BOXED | JZ_VARIABLE_SPREAD);
  if (jz_type_is_flat(local->type) && gain > 0) {
    local->flags |= JZ_VARIABLE_BOXED;
    liveness->has_changed = true;
  } else if (!jz_type_is_flat(local->type) && gain < 0) {
    local->flags |= JZ_VARIABLE_SPREAD;
    liveness->has_changed = true;
  }
}

static void
jz_live_declare_array(jz_variable* local, const jz_expr* value)
{
  if (jz_array_can_spread(value)
      && !(local->flags & (JZ_VARIABLE_ASSIGNED | JZ_VARIABLE_WHOLE))) {
    local->flags |= JZ_VARIABLE_SPREAD;
    local->item_count = (uint16_t)value->collection.item_count;
  }
}

/* The value goes to a place where a struct has to be boxed */
static void
jz_live_boxed(jz_liveness* liveness, jz_expr* expr)
{
  if (liveness->marking && jz_type_can_spread(expr->type)) {
    const jz_expr* root = expr;
    while (root->kind == JZ_EXPR_FIELD
           && jz_type_can_spread(root->field.object->type)) {
      root = root->field.object;
    }
    if (root->kind == JZ_EXPR_LOCAL) {
      root->variable->box_gain +=
        liveness->weight * (JZ_BOX_COST + jz_copy_cost(expr->type));
    }
  }

  jz_live_expr(liveness, expr);
}

/* The value goes to a place for the given type */
static void
jz_live_as(jz_liveness* liveness, jz_expr* expr, const jz_type* type)
{
  if (jz_type_is_flat(type)) {
    jz_live_expr(liveness, expr);
  } else {
    jz_live_boxed(liveness, expr);
  }
}

static void
jz_live_store(jz_liveness* liveness, const jz_variable* local, jz_expr* value)
{
  if (jz_variable_is_flat(local)) {
    liveness->spread = value;
    jz_live_expr(liveness, value);
  } else {
    jz_live_boxed(liveness, value);
  }
}

static void
jz_live_field(jz_liveness* liveness, jz_expr* expr)
{
  jz_expr* object = expr->field.object;
  if (object->kind != JZ_EXPR_LOCAL) {
    jz_live_expr(liveness, object);
    return;
  }

  size_t field = expr->field.field;
  uint64_t bit = (uint64_t)1 << field % 64;
  bool can_take = false;
  jz_live_update* update = liveness->update;
  for (; update; update = update->parent) {
    const jz_expr* target = update->expr;
    if (target->structure.base->variable != object->variable) {
      continue;
    }

    uint64_t* used = &update->is_field_used[field / 64];
    for (size_t i = 0; i < target->structure.init_count; ++i) {
      const jz_field_init* init = &target->structure.inits[i];
      can_take |= init->path_length == 1 && init->path[0] == field
               && !update->is_used && !(*used & bit);
    }
    *used |= bit;
  }

  if (liveness->marking) {
    expr->field.can_take = can_take;
  }
  jz_live_use(liveness, object);
}

/* Has to come before the first visit of what is evaluated with the field */
static void
jz_live_find_late(const jz_liveness* liveness, jz_expr* expr)
{
  if (expr->kind != JZ_EXPR_FIELD) {
    return;
  }

  const jz_expr* object = expr->field.object;
  expr->field.is_late = false;
  const jz_live_update* update =
    object->kind == JZ_EXPR_LOCAL ? liveness->update : NULL;
  for (; update; update = update->parent) {
    const jz_expr* target = update->expr;
    for (size_t i = 0; i < target->structure.init_count; ++i) {
      const jz_field_init* init = &target->structure.inits[i];
      expr->field.is_late |=
        target->structure.base->variable == object->variable
        && init->path_length == 1 && init->path[0] == expr->field.field;
    }
  }
}

static void
jz_live_struct(jz_liveness* liveness, jz_expr* expr)
{
  jz_expr* base = expr->structure.base;
  bool is_deferred = jz_is_deferred_update(expr);
  bool is_flat = jz_type_is_flat(expr->type) || liveness->spread == expr;
  jz_live_update update = {.expr = expr, .parent = liveness->update};
  if (is_deferred) {
    jz_live_expr(liveness, base);
    if (base->is_last_use) {
      liveness->update = &update;
    }
    if (base->is_last_use && !is_flat && liveness->marking) {
      /* It can change in place if it is boxed */
      base->variable->box_gain += liveness->weight * JZ_BOX_COST;
    }
  }

  for (size_t i = expr->structure.init_count; i > 0; --i) {
    jz_expr* value = expr->structure.inits[i - 1].value;
    if (is_flat) {
      jz_live_expr(liveness, value);
    } else {
      jz_live_boxed(liveness, value);
    }
  }

  liveness->update = update.parent;
  if (base && !is_deferred) {
    jz_live_expr(liveness, base);
  }
}

static void
jz_live_block(jz_liveness* liveness, jz_stmt* first);

/* The type is NULL if the match is a statement */
static void
jz_live_match(jz_liveness* liveness,
              const jz_match* match,
              const jz_type* type)
{
  jz_live_set spare = liveness->spare;
  jz_live_set after = jz_live_save(liveness);
  jz_live_set before = jz_live_save(liveness);
  memset(before, 0, liveness->width * sizeof(*before));

  for (size_t i = 0; i < match->arm_count; ++i) {
    const jz_match_arm* arm = &match->arms[i];
    jz_live_copy(liveness, liveness->live, after);
    if (arm->value) {
      jz_live_as(liveness, arm->value, type);
    } else {
      jz_live_block(liveness, arm->body);
    }
    size_t value_count = arm->member ? arm->member->values.count : 0;
    for (size_t j = 0; j < value_count; ++j) {
      if (arm->locals[j]) {
        jz_live_declare(liveness, arm->locals[j],
                        jz_copy_cost(arm->locals[j]->type));
      }
    }
    jz_live_merge(liveness, before, liveness->live);
  }

  jz_live_copy(liveness, liveness->live, before);
  jz_live_expr(liveness, match->subject);
  liveness->spare = spare;
}

static void
jz_live_args(jz_liveness* liveness, const jz_expr* expr, bool late)
{
  bool is_direct = jz_is_direct_call(expr);
  for (size_t i = expr->call.arg_count; i > 0; --i) {
    const jz_call_arg* arg = &expr->call.args[i - 1];
    if (jz_is_read_late(arg->value) != late) {
      continue;
    }
    if (is_direct) {
      const jz_type* function = expr->call.function->type;
      jz_live_as(liveness, arg->value,
                 function->function.params.items[arg->slot]);
    } else {
      jz_live_boxed(liveness, arg->value);
    }
  }
}

static void
jz_live_call(jz_liveness* liveness, jz_expr* expr)
{
  if (jz_is_array_length(expr)) {
    jz_live_items(liveness, expr->call.args[0].value);
    return;
  }

  for (size_t i = 0; i < expr->call.arg_count; ++i) {
    jz_live_find_late(liveness, expr->call.args[i].value);
  }
  jz_live_args(liveness, expr, true);
  jz_live_args(liveness, expr, false);

  if (!expr->call.function) {
    jz_live_expr(liveness, expr->call.callee);
  }
}

static void
jz_live_collection(jz_liveness* liveness, jz_expr* expr)
{
  const jz_collection_item* items = expr->collection.items;
  size_t first = 0;
  if (expr->collection.item_count > 0) {
    jz_live_find_late(liveness, items[0].value);
  }
  if (jz_is_deferred_extension(expr)) {
    jz_live_boxed(liveness, items[0].value);
    first = 1;
  }

  for (size_t i = expr->collection.item_count; i > first; --i) {
    const jz_collection_item* item = &items[i - 1];
    jz_live_boxed(liveness, item->value);
    if (item->key) {
      jz_live_expr(liveness, item->key);
    }
  }
}

static void
jz_live_binary(jz_liveness* liveness, jz_expr* expr)
{
  jz_expr* lhs = expr->binary.lhs;
  jz_expr* rhs = expr->binary.rhs;
  if (expr->kind == JZ_EXPR_COALESCE) {
    jz_live_as(liveness, rhs, expr->type);
    jz_live_expr(liveness, lhs);
  } else if (lhs->type != rhs->type) {
    /* Like an inline struct and an optional one, which are compared boxed */
    jz_live_boxed(liveness, rhs);
    jz_live_boxed(liveness, lhs);
  } else {
    jz_live_expr(liveness, rhs);
    jz_live_expr(liveness, lhs);
  }
}

static void
jz_live_expr(jz_liveness* liveness, jz_expr* expr)
{
  switch (expr->kind) {
    case JZ_EXPR_LOCAL: {
      jz_live_update* update = liveness->update;
      for (; update; update = update->parent) {
        update->is_used |=
          update->expr->structure.base->variable == expr->variable;
      }
      if (jz_local_array(expr)) {
        expr->variable->flags |= JZ_VARIABLE_WHOLE;
      }
      jz_live_use(liveness, expr);
      break;
    }
    case JZ_EXPR_CLOSURE: {
      const jz_hir_function* function = expr->closure.function;
      for (size_t i = function->capture_count; i > 0; --i) {
        jz_live_as(liveness, expr->closure.captures[i - 1],
                   function->captures[i - 1]->type);
      }
      break;
    }
    case JZ_EXPR_NOT:
    case JZ_EXPR_NEGATE:
    case JZ_EXPR_CONVERT:
      jz_live_expr(liveness, expr->operand);
      break;
    case JZ_EXPR_WIDEN:
      jz_live_boxed(liveness, expr->operand);
      break;
    case JZ_EXPR_BINARY:
    case JZ_EXPR_AND:
    case JZ_EXPR_OR:
    case JZ_EXPR_COALESCE:
      jz_live_binary(liveness, expr);
      break;
    case JZ_EXPR_FIELD:
      jz_live_field(liveness, expr);
      break;
    case JZ_EXPR_INDEX:
      jz_live_expr(liveness, expr->index.index);
      jz_live_items(liveness, expr->index.object);
      break;
    case JZ_EXPR_MATCH:
      jz_live_match(liveness, expr->match, expr->type);
      break;
    case JZ_EXPR_VARIANT:
    case JZ_EXPR_CALL:
      jz_live_call(liveness, expr);
      break;
    case JZ_EXPR_STRUCT:
      jz_live_struct(liveness, expr);
      break;
    case JZ_EXPR_ARRAY:
    case JZ_EXPR_DICT:
      jz_live_collection(liveness, expr);
      break;
    default:
      break;
  }
}

/* Expects what is needed after the loop, and leaves what is needed before */
static void
jz_live_loop_pass(jz_liveness* liveness, jz_stmt* stmt, jz_live_set after)
{
  jz_live_block(liveness, stmt->body);
  if (stmt->kind == JZ_STMT_FOR) {
    jz_live_declare(liveness, stmt->local, jz_copy_cost(stmt->local->type));
    if (stmt->key) {
      jz_live_declare(liveness, stmt->key, jz_copy_cost(stmt->key->type));
    }
    if (stmt->index) {
      jz_live_end(liveness, stmt->index);
    }
  }
  jz_live_merge(liveness, liveness->live, after);
  if (stmt->kind == JZ_STMT_WHILE) {
    jz_live_expr(liveness, stmt->value);
  }
}

static void
jz_live_repeat(jz_liveness* liveness, jz_stmt* stmt)
{
  /* The first pass finds what the next round of the loop needs */
  jz_live_loop loop = {
    .at_break = jz_live_save(liveness),
    .at_continue = jz_live_save(liveness),
    .parent = liveness->loop,
  };
  bool marking = liveness->marking;
  int64_t weight = liveness->weight;
  if (weight < JZ_LOOP_WEIGHT_MAX) {
    liveness->weight *= JZ_LOOP_WEIGHT;
  }
  liveness->loop = &loop;
  liveness->marking = false;
  jz_live_loop_pass(liveness, stmt, loop.at_break);
  liveness->marking = marking;

  if (marking) {
    jz_live_merge(liveness, liveness->live, loop.at_continue);
    jz_live_copy(liveness, loop.at_continue, liveness->live);
    jz_live_loop_pass(liveness, stmt, loop.at_break);
  }

  liveness->weight = weight;
  liveness->loop = loop.parent;
  if (stmt->kind == JZ_STMT_FOR) {
    jz_live_items(liveness, stmt->value);
  }
}

static void
jz_live_statement(jz_liveness* liveness, jz_stmt* stmt)
{
  jz_live_set spare = liveness->spare;

  switch (stmt->kind) {
    case JZ_STMT_LET_LOCAL:
      jz_live_declare(liveness, stmt->local,
                      jz_live_source_gain(stmt->local, stmt->value));
      jz_live_declare_array(stmt->local, stmt->value);
      jz_live_store(liveness, stmt->local, stmt->value);
      break;
    case JZ_STMT_ASSIGN_LOCAL:
      jz_live_end(liveness, stmt->local);
      if (liveness->marking) {
        stmt->local->box_gain +=
          liveness->weight * jz_live_source_gain(stmt->local, stmt->value);
      }
      jz_live_store(liveness, stmt->local, stmt->value);
      break;
    case JZ_STMT_EXPRESSION:
      jz_live_expr(liveness, stmt->value);
      break;
    case JZ_STMT_LET_GLOBAL:
      jz_live_as(liveness, stmt->value, stmt->global->type);
      break;
    case JZ_STMT_ASSIGN_GLOBAL:
      jz_live_as(liveness, stmt->value, stmt->global->type);
      if (stmt->local) {
        jz_live_end(liveness, stmt->local);
      }
      break;
    case JZ_STMT_RETURN:
      memset(liveness->live, 0, liveness->width * sizeof(*liveness->live));
      if (stmt->value) {
        jz_live_as(liveness, stmt->value, liveness->result);
      }
      break;
    case JZ_STMT_IF: {
      jz_live_set after = jz_live_save(liveness);
      jz_live_block(liveness, stmt->otherwise);
      jz_live_set otherwise = jz_live_save(liveness);
      jz_live_copy(liveness, liveness->live, after);
      jz_live_block(liveness, stmt->body);
      jz_live_merge(liveness, liveness->live, otherwise);
      jz_live_expr(liveness, stmt->value);
      break;
    }
    case JZ_STMT_MATCH:
      jz_live_match(liveness, stmt->match, NULL);
      break;
    case JZ_STMT_WHILE:
    case JZ_STMT_FOR:
      jz_live_repeat(liveness, stmt);
      break;
    case JZ_STMT_BREAK:
      jz_live_copy(liveness, liveness->live, liveness->loop->at_break);
      break;
    case JZ_STMT_CONTINUE:
      jz_live_copy(liveness, liveness->live, liveness->loop->at_continue);
      break;
  }

  liveness->spare = spare;
}

static jz_stmt*
jz_reverse_statements(jz_stmt* stmt)
{
  jz_stmt* reversed = NULL;
  while (stmt) {
    jz_stmt* next = stmt->next;
    stmt->next = reversed;
    reversed = stmt;
    stmt = next;
  }

  return reversed;
}

static void
jz_live_block(jz_liveness* liveness, jz_stmt* first)
{
  jz_stmt* last = jz_reverse_statements(first);
  for (jz_stmt* stmt = last; stmt; stmt = stmt->next) {
    jz_live_statement(liveness, stmt);
  }
  jz_reverse_statements(last);
}

static void
jz_live_prepare(jz_liveness* liveness, const jz_stmt* stmt);

/* Only the whole value of a statement can have blocks in it */
static void
jz_live_prepare_arms(jz_liveness* liveness, const jz_match* match)
{
  for (size_t i = 0; i < match->arm_count; ++i) {
    const jz_match_arm* arm = &match->arms[i];
    jz_live_prepare(liveness, arm->body);
    if (arm->value && arm->value->kind == JZ_EXPR_MATCH) {
      jz_live_prepare_arms(liveness, arm->value->match);
    }
  }
}

/* Numbers the locals, and finds how deep the statements are nested */
static void
jz_live_prepare(jz_liveness* liveness, const jz_stmt* stmt)
{
  if (++liveness->depth > liveness->max_depth) {
    liveness->max_depth = liveness->depth;
  }

  for (; stmt; stmt = stmt->next) {
    if (stmt->kind == JZ_STMT_LET_LOCAL || stmt->kind == JZ_STMT_FOR
        || (stmt->kind == JZ_STMT_ASSIGN_GLOBAL && stmt->local)) {
      stmt->local->index = liveness->local_count++;
    }
    if (stmt->kind == JZ_STMT_IF || stmt->kind == JZ_STMT_WHILE
        || stmt->kind == JZ_STMT_FOR) {
      jz_live_prepare(liveness, stmt->body);
      jz_live_prepare(liveness, stmt->otherwise);
    }
    if (stmt->index) {
      stmt->index->index = liveness->local_count++;
    }
    if (stmt->key) {
      stmt->key->index = liveness->local_count++;
    }
    if (stmt->match) {
      jz_live_prepare_arms(liveness, stmt->match);
    } else if (stmt->value && stmt->value->kind == JZ_EXPR_MATCH) {
      jz_live_prepare_arms(liveness, stmt->value->match);
    }
  }

  --liveness->depth;
}

bool
jz_analyze_locals(const jz_hir_function* function)
{
  jz_liveness liveness = {
    .marking = true,
    .weight = 1,
    .result = function->type->function.result,
  };
  for (size_t i = 0; i < function->type->function.params.count; ++i) {
    function->params[i].index = liveness.local_count++;
  }
  for (size_t i = 0; i < function->capture_count; ++i) {
    function->captures[i]->index = liveness.local_count++;
  }
  size_t match_count = 0;
  const jz_match* match = function->matches;
  for (; match; match = match->next) {
    ++match_count;
    for (size_t i = 0; i < match->arm_count; ++i) {
      const jz_match_arm* arm = &match->arms[i];
      size_t value_count = arm->member ? arm->member->values.count : 0;
      for (size_t j = 0; j < value_count; ++j) {
        if (arm->locals[j]) {
          arm->locals[j]->index = liveness.local_count++;
        }
      }
    }
  }
  jz_live_prepare(&liveness, function->body);
  if (liveness.local_count == 0) {
    return true;
  }

  /* Every statement around another one, and every match, saves two at most */
  liveness.width = (liveness.local_count + 63) / 64;
  size_t set_count = 1 + 2 * (liveness.max_depth + match_count);
  uint64_t* sets = calloc(set_count * liveness.width, sizeof(*sets));
  if (!sets) {
    return false;
  }

  liveness.live = sets;
  liveness.spare = sets + liveness.width;
  jz_live_block(&liveness, function->body);
  if (liveness.has_changed) {
    /* The form of a local also depends on the locals that its values are from */
    memset(liveness.live, 0, liveness.width * sizeof(*sets));
    jz_live_block(&liveness, function->body);
  }
  free(sets);
  return true;
}
