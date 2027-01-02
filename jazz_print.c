/*
 * What `jazz` shows with --ast and --bytecode. On Windows, the library can't
 * print to the stdout of the program, so only text comes from there.
 */
#include "jazz_print.h"

#include "src/jz_arena.h"
#include "src/jz_bytecode.h"
#include "src/jz_lexer.h"
#include "src/jz_parser.h"
#include "src/jz_report.h"
#include "src/jz_token.h"
#include "src/jz_value.h"
#include "src/jz_value_json.h"
#include "src/jz_vm.h"

#include <yyjson.h>

#include <ctype.h>
#include <stdio.h>

/*
 * Strings are referenced rather than copied, so the document must not
 * outlive the tokens and the source text.
 */
static yyjson_mut_val*
jazz_ast_token(yyjson_mut_doc* doc, const jz_token* token)
{
  const char* kind;
  yyjson_mut_val* value;

  switch (token->kind) {
    case JZ_TOKEN_IDENT:
      kind = "ident";
      value = yyjson_mut_strn(doc, token->ident.start, token->ident.length);
      break;
    case JZ_TOKEN_KEYWORD:
      kind = "keyword";
      value = yyjson_mut_str(doc, jz_token_keyword_spelling(token->keyword));
      break;
    case JZ_TOKEN_NUMBER_I32:
      kind = "int";
      value = yyjson_mut_sint(doc, token->i32);
      break;
    case JZ_TOKEN_NUMBER_F32:
      kind = "float";
      value = yyjson_mut_float(doc, token->f32);
      break;
    case JZ_TOKEN_PUNCT:
      kind = "punct";
      value = yyjson_mut_str(doc, jz_token_punct_spelling(token->punct));
      break;
    case JZ_TOKEN_STRING:
      kind = "string";
      value = yyjson_mut_str(doc, token->string);
      break;
    case JZ_TOKEN_EOF:
      kind = "eof";
      value = yyjson_mut_null(doc);
      break;
    case JZ_TOKEN_INVALID:
    default:
      kind = "invalid";
      value = yyjson_mut_null(doc);
      break;
  }

  yyjson_mut_val* object = yyjson_mut_obj(doc);
  bool ok = yyjson_mut_obj_add_str(doc, object, "token", kind)
         && yyjson_mut_obj_add_val(doc, object, "value", value)
         && yyjson_mut_obj_add_uint(doc, object, "line", token->line)
         && yyjson_mut_obj_add_uint(doc, object, "column", token->column);
  return ok ? object : NULL;
}

static yyjson_mut_val*
jazz_ast_node(yyjson_mut_doc* doc, const jz_ast_node* node);

static yyjson_mut_val*
jazz_ast_list(yyjson_mut_doc* doc, const jz_ast_nodes* nodes)
{
  yyjson_mut_val* array = yyjson_mut_arr(doc);
  const jz_ast_node* node = nodes->first;
  for (; node; node = node->next) {
    if (!yyjson_mut_arr_add_val(array, jazz_ast_node(doc, node))) {
      return NULL;
    }
  }

  return array;
}

static yyjson_mut_val*
jazz_ast_rule(yyjson_mut_doc* doc, const jz_ast_node* node)
{
  const char* rule = jz_rule_spelling(node->rule);
  yyjson_mut_val* children = jazz_ast_list(doc, &node->children);

  yyjson_mut_val* object = yyjson_mut_obj(doc);
  bool ok = yyjson_mut_obj_add_str(doc, object, "rule", rule)
         && yyjson_mut_obj_add_val(doc, object, "children", children);
  return ok ? object : NULL;
}

static yyjson_mut_val*
jazz_ast_binary(yyjson_mut_doc* doc, const jz_ast_node* node)
{
  yyjson_mut_val* op = jazz_ast_token(doc, node->binary.op);
  yyjson_mut_val* lhs = jazz_ast_node(doc, node->binary.lhs);
  yyjson_mut_val* rhs = jazz_ast_node(doc, node->binary.rhs);

  yyjson_mut_val* object = yyjson_mut_obj(doc);
  bool ok = yyjson_mut_obj_add_str(doc, object, "rule", "binary")
         && yyjson_mut_obj_add_val(doc, object, "op", op)
         && yyjson_mut_obj_add_val(doc, object, "lhs", lhs)
         && yyjson_mut_obj_add_val(doc, object, "rhs", rhs);
  return ok ? object : NULL;
}

static yyjson_mut_val*
jazz_ast_unary(yyjson_mut_doc* doc, const jz_ast_node* node)
{
  yyjson_mut_val* op = jazz_ast_token(doc, node->unary.op);
  yyjson_mut_val* operand = jazz_ast_node(doc, node->unary.operand);

  yyjson_mut_val* object = yyjson_mut_obj(doc);
  bool ok = yyjson_mut_obj_add_str(doc, object, "rule", "unary")
         && yyjson_mut_obj_add_val(doc, object, "op", op)
         && yyjson_mut_obj_add_val(doc, object, "operand", operand);
  return ok ? object : NULL;
}

static yyjson_mut_val*
jazz_ast_member(yyjson_mut_doc* doc, const jz_ast_node* node)
{
  yyjson_mut_val* target = jazz_ast_node(doc, node->member.object);
  yyjson_mut_val* name = jazz_ast_token(doc, node->member.name);

  yyjson_mut_val* object = yyjson_mut_obj(doc);
  bool ok = yyjson_mut_obj_add_str(doc, object, "rule", "member")
         && yyjson_mut_obj_add_val(doc, object, "object", target)
         && yyjson_mut_obj_add_val(doc, object, "name", name);
  return ok ? object : NULL;
}

static yyjson_mut_val*
jazz_ast_index(yyjson_mut_doc* doc, const jz_ast_node* node)
{
  yyjson_mut_val* target = jazz_ast_node(doc, node->index.object);
  yyjson_mut_val* index = jazz_ast_node(doc, node->index.index);

  yyjson_mut_val* object = yyjson_mut_obj(doc);
  bool ok = yyjson_mut_obj_add_str(doc, object, "rule", "index")
         && yyjson_mut_obj_add_val(doc, object, "object", target)
         && yyjson_mut_obj_add_val(doc, object, "index", index);
  return ok ? object : NULL;
}

static yyjson_mut_val*
jazz_ast_call(yyjson_mut_doc* doc, const jz_ast_node* node)
{
  yyjson_mut_val* callee = jazz_ast_node(doc, node->call.callee);
  yyjson_mut_val* args = jazz_ast_list(doc, &node->call.args);

  yyjson_mut_val* object = yyjson_mut_obj(doc);
  bool ok = yyjson_mut_obj_add_str(doc, object, "rule", "call")
         && yyjson_mut_obj_add_val(doc, object, "callee", callee);
  if (node->call.type_args) {
    yyjson_mut_val* types = jazz_ast_node(doc, node->call.type_args);
    ok = ok && yyjson_mut_obj_add_val(doc, object, "type_args", types);
  }
  ok = ok && yyjson_mut_obj_add_val(doc, object, "args", args);
  return ok ? object : NULL;
}

static yyjson_mut_val*
jazz_ast_node(yyjson_mut_doc* doc, const jz_ast_node* node)
{
  switch (node->kind) {
    case JZ_AST_NODE_TOKEN:
      return jazz_ast_token(doc, node->token);
    case JZ_AST_NODE_RULE:
      return jazz_ast_rule(doc, node);
    case JZ_AST_NODE_BINARY:
      return jazz_ast_binary(doc, node);
    case JZ_AST_NODE_UNARY:
      return jazz_ast_unary(doc, node);
    case JZ_AST_NODE_MEMBER:
      return jazz_ast_member(doc, node);
    case JZ_AST_NODE_INDEX:
      return jazz_ast_index(doc, node);
    case JZ_AST_NODE_CALL:
      return jazz_ast_call(doc, node);
    default:
      return NULL;
  }
}

static bool
jazz_ast_write(const jz_ast_node* root)
{
  yyjson_mut_doc* doc = yyjson_mut_doc_new(NULL);
  yyjson_mut_val* value = doc ? jazz_ast_node(doc, root) : NULL;
  if (value) {
    yyjson_mut_doc_set_root(doc, value);
  }

  const yyjson_write_flag flags = YYJSON_WRITE_PRETTY_TWO_SPACES
                                | YYJSON_WRITE_NEWLINE_AT_END;
  bool ok = value && yyjson_mut_write_fp(stdout, doc, flags, NULL, NULL);
  if (!ok) {
    fprintf(stderr, "Can't write the syntax tree\n");
  }
  yyjson_mut_doc_free(doc);
  return ok;
}

bool
jazz_print_ast(const char* text)
{
  jz_token_array tokens;
  jz_syntax_error error;
  jz_arena arena = {0};
  jz_ast_node* program = jz_tokenize(&tokens, text, NULL, &error)
                         ? jz_parse(&arena, &tokens, &error)
                         : NULL;
  if (!program) {
    jz_report_syntax(NULL, NULL, &error);
  }
  bool ok = program && jazz_ast_write(program);

  jz_arena_free(&arena);
  jz_token_array_clear(&tokens);
  return ok;
}

typedef enum
{
  JAZZ_LAYOUT_NONE,
  JAZZ_LAYOUT_A,
  JAZZ_LAYOUT_AB,
  JAZZ_LAYOUT_ABC,
  JAZZ_LAYOUT_ABS,
  JAZZ_LAYOUT_ABK,
  JAZZ_LAYOUT_INT,
  JAZZ_LAYOUT_CONST,
  JAZZ_LAYOUT_GLOBAL,
  JAZZ_LAYOUT_JUMP,
  JAZZ_LAYOUT_TEST,
  JAZZ_LAYOUT_GET_FIELD,
  JAZZ_LAYOUT_SET_FIELD,
  JAZZ_LAYOUT_STRUCT,
  JAZZ_LAYOUT_FUNCTION,
} jazz_layout;

typedef struct
{
  const char* name;
  jazz_layout layout;
} jazz_opcode_info;

static const jazz_opcode_info jazz_opcodes[] = {
#define X(name, layout) [JZ_OP_##name] = {#name, JAZZ_LAYOUT_##layout},
  JZ_OPCODES(X)
#undef X
};

static void
jazz_print_opcode(const char* name)
{
  char text[20] = {0};
  for (size_t i = 0; name[i] && i < sizeof(text) - 1; ++i) {
    text[i] = (char)tolower((unsigned char)name[i]);
  }
  printf("%-15s ", text);
}

/* Strings get quotes, and stay on one line */
static void
jazz_print_constant(jz_value constant)
{
  jz_value string;
  bool ok = jz_get_kind(constant) == JZ_KIND_STRING
            ? jz_value_json_string(constant, JZ_JSON_COMPACT, &string)
            : jz_value_to_string(constant, &string);
  const char* text;
  size_t length;
  if (ok && jz_get_string(string, &text, &length)) {
    fwrite(text, 1, length, stdout);
    jz_release(string);
  }
}

static void
jazz_print_instruction(const jz_program* program,
                       const jz_function* function,
                       size_t index)
{
  jz_instruction code = function->code[index];
  const jazz_opcode_info* info = &jazz_opcodes[jz_decode_op(code)];
  unsigned a = jz_decode_a(code);
  unsigned b = jz_decode_b(code);
  unsigned c = jz_decode_c(code);
  unsigned bx = jz_decode_bx(code);
  int sbx = jz_decode_sbx(code);
  long long target = (long long)index + 1 + sbx;

  printf("  %4zu  line %-4u ", index, function->lines[index]);
  jazz_print_opcode(info->name);
  switch (info->layout) {
    case JAZZ_LAYOUT_NONE:
      break;
    case JAZZ_LAYOUT_A:
      printf("r%u", a);
      break;
    case JAZZ_LAYOUT_AB:
      printf("r%u r%u", a, b);
      break;
    case JAZZ_LAYOUT_ABC:
      printf("r%u r%u r%u", a, b, c);
      break;
    case JAZZ_LAYOUT_ABS:
      printf("r%u r%u %d", a, b, jz_decode_sc(code));
      break;
    case JAZZ_LAYOUT_ABK:
      printf("r%u r%u ", a, b);
      jazz_print_constant(function->constants[c]);
      break;
    case JAZZ_LAYOUT_INT:
      printf("r%u %d", a, sbx);
      break;
    case JAZZ_LAYOUT_CONST:
      printf("r%u ", a);
      jazz_print_constant(function->constants[bx]);
      break;
    case JAZZ_LAYOUT_GLOBAL:
      printf("r%u %s", a, program->global_names[bx]);
      break;
    case JAZZ_LAYOUT_JUMP:
      printf("-> %lld", target);
      break;
    case JAZZ_LAYOUT_TEST:
      printf("r%u -> %lld", a, target);
      break;
    case JAZZ_LAYOUT_GET_FIELD:
      printf("r%u r%u .%u", a, b, c);
      break;
    case JAZZ_LAYOUT_SET_FIELD:
      printf("r%u .%u r%u", a, b, c);
      break;
    case JAZZ_LAYOUT_STRUCT:
      printf("r%u %s", a, program->structs[bx]->name.text);
      break;
    case JAZZ_LAYOUT_FUNCTION:
      printf("r%u %s", a, program->functions[bx].name);
      break;
  }
  putchar('\n');
}

bool
jazz_print_bytecode(jz_vm* vm, const char* text)
{
  jz_program program;
  if (!jz_program_load(&program, vm, "", NULL, NULL, text)) {
    return false;
  }

  const char* separator = "";
  for (size_t i = 0; i < program.function_count; ++i) {
    const jz_function* function = &program.functions[i];
    if (function->external) {
      continue;
    }

    printf("%s%s: %zu params, ", separator, function->name,
           function->param_count);
    if (function->capture_count > 0) {
      printf("%zu captures, ", function->capture_count);
    }
    printf("%zu registers\n", function->register_count);
    for (size_t j = 0; j < function->code_count; ++j) {
      jazz_print_instruction(&program, function, j);
    }
    separator = "\n";
  }

  jz_program_free(&program);
  return true;
}
