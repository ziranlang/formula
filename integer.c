#include "ziran_formula.h"

#include <math.h>
#include <stdbool.h>
#include <string.h>

enum { INPUT_LIMIT = 256 };

typedef enum {
  OPEN,
  OR,
  AND,
  NOT,
  EQUAL,
  UNEQUAL,
  LESS,
  LESS_EQUAL,
  GREATER,
  GREATER_EQUAL,
  ADD,
  SUBTRACT,
  MULTIPLY,
  DIVIDE,
  MODULO,
  NEGATE
} Operator;

static const struct {
  const char *text;
  Operator operator;
} binary_tokens[] = {
    {"||", OR},      {"or", OR},      {"&&", AND},        {"and", AND},
    {"==", EQUAL},   {"!=", UNEQUAL}, {"<=", LESS_EQUAL}, {">=", GREATER_EQUAL},
    {"<", LESS},     {">", GREATER},  {"=", EQUAL},       {"+", ADD},
    {"-", SUBTRACT}, {"*", MULTIPLY}, {"/", DIVIDE},      {"%", MODULO}};

static const unsigned precedence[] = {
    [OPEN] = 0,    [OR] = 1,       [AND] = 2,        [NOT] = 3,     [EQUAL] = 4,
    [UNEQUAL] = 4, [LESS] = 4,     [LESS_EQUAL] = 4, [GREATER] = 4, [GREATER_EQUAL] = 4,
    [ADD] = 5,     [SUBTRACT] = 5, [MULTIPLY] = 6,   [DIVIDE] = 6,  [MODULO] = 6,
    [NEGATE] = 7};

typedef struct {
  ZxRuntime *runtime;
  ZxValue values;
  const uint16_t *text;
  size_t length, at;
  bool ok;
  double limit;
  double operands[INPUT_LIMIT];
  size_t operand_count;
  Operator operators[INPUT_LIMIT];
  size_t operator_count;
} Parser;

static bool letter(uint16_t code) {
  return (code >= 'A' && code <= 'Z') || (code >= 'a' && code <= 'z') || code == '_';
}

static bool digit(uint16_t code) {
  return code >= '0' && code <= '9';
}

static uint16_t at(const Parser *parser, size_t index) {
  return index < parser->length ? parser->text[index] : 0;
}

static void skip(Parser *parser) {
  while (at(parser, parser->at) == ' ' || at(parser, parser->at) == '\t') {
    parser->at++;
  }
}

static bool take(Parser *parser, const char *token) {
  skip(parser);
  size_t length = strlen(token);
  if (length > parser->length - parser->at) {
    return false;
  }
  size_t end = parser->at + length;
  uint16_t next = at(parser, end);
  if (letter(token[0]) && (letter(next) || digit(next))) {
    return false;
  }
  for (size_t i = 0; i < length; i++) {
    if (parser->text[parser->at + i] != (unsigned char)token[i]) {
      return false;
    }
  }
  parser->at = end;
  return true;
}

static double clamp(double limit, double value) {
  if (isnan(limit) || isnan(value)) {
    return NAN;
  }
  if (limit == 0) {
    return signbit(limit) ? 0 : copysign(0, value);
  }
  return fmax(-limit, fmin(limit, value));
}

static double primary(Parser *parser) {
  skip(parser);
  size_t start = parser->at;
  uint16_t code = at(parser, start);
  if (digit(code)) {
    double value = 0;
    while (digit(code)) {
      if (parser->at - start < 10) {
        value = value * 10 + code - '0';
      }
      code = at(parser, ++parser->at);
    }
    if (parser->at - start > 9) {
      parser->ok = false;
    }
    return value;
  }
  if (letter(code)) {
    do {
      code = at(parser, ++parser->at);
    } while (letter(code) || digit(code));
    ZxValue name = zx_string(parser->runtime, parser->text + start, parser->at - start);
    ZxValue value = zx_get(parser->runtime, parser->values, name);
    if (value.type == ZX_NUMBER) {
      return value.number;
    }
  }
  parser->ok = false;
  return 0;
}

static Operator binary(Parser *parser) {
  for (size_t i = 0; i < sizeof binary_tokens / sizeof *binary_tokens; i++) {
    if (take(parser, binary_tokens[i].text)) {
      return binary_tokens[i].operator;
    }
  }
  parser->ok = false;
  return OPEN;
}

static double apply(Operator operator, double left, double right, double limit) {
  switch (operator) {
  case ADD:
    return clamp(limit, left + right);
  case SUBTRACT:
    return clamp(limit, left - right);
  case MULTIPLY:
    return clamp(limit, left * right);
  case DIVIDE:
    return right == 0 ? 0 : floor(left / right);
  case MODULO:
    return right == 0 ? 0 : left - floor(left / right) * right;
  case EQUAL:
    return left == right;
  case UNEQUAL:
    return left != right;
  case LESS:
    return left < right;
  case LESS_EQUAL:
    return left <= right;
  case GREATER:
    return left > right;
  case GREATER_EQUAL:
    return left >= right;
  case AND:
    return left != 0 && right != 0;
  case OR:
    return left != 0 || right != 0;
  default:
    return 0;
  }
}

static void reduce(Parser *parser) {
  Operator operator= parser->operators[--parser->operator_count];
  bool unary = operator== NOT || operator== NEGATE;
  if (parser->operand_count < (unary ? 1u : 2u)) {
    parser->ok = false;
    return;
  }
  if (unary) {
    double *operand = &parser->operands[parser->operand_count - 1];
    *operand = operator== NOT ? *operand == 0 : - * operand;
    return;
  }
  double right = parser->operands[--parser->operand_count];
  double *left = &parser->operands[parser->operand_count - 1];
  *left = apply(operator, * left, right, parser->limit);
}

static void parse(Parser *parser) {
  // Each token occupies one or more input units, bounding all three stacks.
  bool comparisons[INPUT_LIMIT];
  size_t depth = 0;
  bool compared = false, expected = true, allow_not = true;
  while (parser->ok) {
    skip(parser);
    if (parser->at == parser->length) {
      break;
    }
    if (expected) {
      if (take(parser, "(")) {
        comparisons[depth++] = compared;
        compared = false;
        allow_not = true;
        parser->operators[parser->operator_count++] = OPEN;
      } else if (allow_not && (take(parser, "!") || take(parser, "not"))) {
        parser->operators[parser->operator_count++] = NOT;
      } else if (take(parser, "-")) {
        parser->operators[parser->operator_count++] = NEGATE;
        allow_not = false;
      } else {
        parser->operands[parser->operand_count++] = primary(parser);
        expected = false;
      }
      continue;
    }
    if (take(parser, ")")) {
      while (parser->ok && parser->operator_count > 0 &&
             parser->operators[parser->operator_count - 1] != OPEN) {
        reduce(parser);
      }
      if (!parser->operator_count || !depth) {
        parser->ok = false;
      } else {
        parser->operator_count--;
        compared = comparisons[--depth];
      }
      continue;
    }
    Operator operator= binary(parser);
    unsigned rank = precedence[operator];
    if (!parser->ok || (rank == 4 && compared)) {
      parser->ok = false;
      break;
    }
    if (rank == 4) {
      compared = true;
    }
    if (rank < 3) {
      compared = false;
    }
    while (parser->ok && parser->operator_count > 0 &&
           precedence[parser->operators[parser->operator_count - 1]] >= rank) {
      reduce(parser);
    }
    parser->operators[parser->operator_count++] = operator;
    expected = true;
    allow_not = rank < 3;
  }
  if (expected || depth != 0) {
    parser->ok = false;
  }
  while (parser->ok && parser->operator_count > 0) {
    reduce(parser);
  }
}

static ZxValue evaluate(ZxRuntime *r, ZxValue self, const ZxValue *args, size_t count) {
  (void)self;
  if (count < 3 || args[0].type != ZX_STRING) {
    zx_error("formula.evaluate requires text, values and a limit");
  }
  size_t length = args[0].heap->length;
  Parser parser = {.runtime = r,
                   .values = args[1],
                   .text = args[0].heap->text,
                   .length = length,
                   .ok = length > 0 && length < INPUT_LIMIT,
                   .limit = zx_check_number(args, count, 2, "formula.evaluate")};
  parse(&parser);
  ZxValue keys[] = {zx_utf8(r, "ok"), zx_utf8(r, "value")};
  ZxValue items[] = {
      zx_boolean(parser.ok && parser.at == length && parser.operand_count == 1),
      zx_number(parser.operand_count ? parser.operands[0] : 0)};
  return zx_object(r, keys, items, 2);
}

void zx_formula_register(ZxRuntime *r, void *platform) {
  (void)platform;
  zx_register_native(r, "formula.evaluate", evaluate);
  zx_formula_reference_register(r);
  zx_formula_number_register(r);
}
