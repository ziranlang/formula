#include <stdlib.h>
#include <string.h>
#include <ziran_value.h>

#include "dates.h"
#include "engine.h"

/* The engine for programs in every language: calculates one formula over cells
 * that a function supplies. Errors in cells and results are records with the
 * error's name, so that they never pass for text. */

typedef struct {
  zx_value cells;
  FormulaArena *arena;
  char *sheet;
} Source;

static zx_value from_text(const char *text, uint32_t length) {
  return zxv_string_from_utf8(text, length);
}

static zx_value from_value(const FormulaValue *value) {
  switch (value->kind) {
  case FORMULA_NUMBER:
    return zxv_number(value->as.number);
  case FORMULA_TEXT:
    return from_text(value->as.text, value->length);
  case FORMULA_LOGICAL:
    return zxv_boolean(value->as.logical);
  case FORMULA_ERROR:
    return zxv_record("error", zxv_string(formula_error_text(value->error)));
  default:
    return zxv_null();
  }
}

static FormulaValue to_value(zx_value source, FormulaArena *arena) {
  FormulaValue value;
  memset(&value, 0, sizeof value);
  zx_value type = zxv_typeof(source);
  if (zxv_is_number(source)) {
    value.kind = FORMULA_NUMBER;
    value.as.number = zxv_as_number(source);
    if (value.as.number - value.as.number != 0) {
      value.kind = FORMULA_ERROR;
      value.error = FORMULA_ERROR_NUMBER;
    }
  } else if (zxv_is_string(source)) {
    char *text = zxv_utf8(source);
    size_t length = text ? strlen(text) : 0;
    char *copy = text ? formula_allocate(arena, length + 1) : NULL;
    value.kind = copy ? FORMULA_TEXT : FORMULA_ERROR;
    value.error = FORMULA_ERROR_MEMORY;
    if (copy) {
      memcpy(copy, text, length + 1);
      value.length = (uint32_t)length;
      value.as.text = copy;
    }
    free(text);
  } else if (zxv_equal(type, zxv_string("boolean"))) {
    value.kind = FORMULA_LOGICAL;
    value.as.logical = zxv_truth(source) != 0;
  } else if (zxv_truth(source)) {
    zx_value name = zxv_get(source, zxv_string("error"));
    char *text = zxv_is_string(name) ? zxv_utf8(name) : NULL;
    value.kind = FORMULA_ERROR;
    value.error = (uint8_t)(text ? formula_error_from(text, strlen(text)) : 0);
    value.error = value.error ? value.error : FORMULA_ERROR_VALUE;
    free(text);
  }
  return value;
}

static FormulaValue read_cell(void *state, int32_t sheet, int32_t row, int32_t column) {
  Source *source = state;
  if (!zxv_truth(source->cells)) {
    FormulaValue empty;
    memset(&empty, 0, sizeof empty);
    return empty;
  }
  (void)sheet;
  zx_value name = source->sheet ? zxv_string(source->sheet) : zxv_string("");
  return to_value(zxv_call3(source->cells, zxv_number(row), zxv_number(column), name),
                  source->arena);
}

static int32_t find_sheet(void *state, const char *name, uint32_t length) {
  (void)state;
  (void)name;
  (void)length;
  return 0;
}

/* Local time as a serial day. */
static double now(void *state) {
  zx_value local = zxv_local_time(floor(zxv_now() / 1000));
  (void)state;
  double day =
      formula_serial((int)zxv_as_number(zxv_get(local, zxv_string("year"))),
                     (int)zxv_as_number(zxv_get(local, zxv_string("month"))),
                     (int)zxv_as_number(zxv_get(local, zxv_string("day"))), false);
  double seconds = zxv_as_number(zxv_get(local, zxv_string("hour"))) * 3600 +
                   zxv_as_number(zxv_get(local, zxv_string("min"))) * 60 +
                   zxv_as_number(zxv_get(local, zxv_string("sec")));
  return day + seconds / 86400;
}

static FormulaTree *read_formula(zx_value formula) {
  if (!zxv_is_string(formula)) {
    zxv_throw(zxv_type_error(zxv_string("a formula is text")));
  }
  char *text = zxv_utf8(formula);
  FormulaTree *tree = text ? formula_parse(text, strlen(text)) : NULL;
  free(text);
  if (!tree) {
    zxv_throw(zxv_error(zxv_string("this is not a formula")));
  }
  return tree;
}

static zx_value run(zx_value formula, zx_value cells, bool array) {
  FormulaTree *tree = read_formula(formula);
  FormulaArena arena = {NULL, 0};
  Source source = {cells, &arena, NULL};
  FormulaHost host;
  FormulaContext context;
  memset(&host, 0, sizeof host);
  memset(&context, 0, sizeof context);
  host.state = &source;
  host.cell = read_cell;
  host.find_sheet = find_sheet;
  host.now = now;
  context.host = &host;
  context.arena = &arena;
  context.tree = tree;
  context.array = array;
  FormulaValue value = formula_calculate(&context);
  zx_value result;
  if (value.kind == FORMULA_MATRIX) {
    const FormulaMatrix *matrix = value.as.matrix;
    result = zxv_array();
    for (int32_t row = 0; row < matrix->rows; row++) {
      zx_value line = zxv_array();
      for (int32_t column = 0; column < matrix->columns; column++) {
        zxv_append(line, from_value(&matrix->values[row * matrix->columns + column]));
      }
      zxv_append(result, line);
    }
  } else {
    result = from_value(&value);
  }
  formula_arena_free(&arena);
  formula_tree_free(tree);
  return result;
}

static zx_value calculate(zx_value formula, zx_value cells) {
  return run(formula, cells, false);
}

static zx_value calculate_array(zx_value formula, zx_value cells) {
  return run(formula, cells, true);
}

static void zx_module_init(void) {
  zxv_type_source(
      "export interface FormulaError { error: string; }\n"
      "export type FormulaValue = number | string | boolean | null | FormulaError;\n"
      "export type FormulaCells = (row: number, column: number, sheet: string) => "
      "FormulaValue;\n"
      "export declare const calculate: (formula: string, cells?: FormulaCells) => "
      "FormulaValue;\n"
      "export declare const calculateArray: (formula: string, cells?: FormulaCells) => "
      "FormulaValue | FormulaValue[][];\n");
  zxv_load("./value.c");
  zxv_load("./typed.c");
  zxv_load("./parse.c");
  zxv_load("./evaluate.c");
  zxv_load("./format.c");
  zxv_load("./rewrite.c");
  zxv_load("./functions/collect.c");
  zxv_load("./functions/condition.c");
  zxv_load("./functions/dates.c");
  zxv_load("./functions/gamma.c");
  zxv_load("./functions/information.c");
  zxv_load("./functions/known.c");
  zxv_load("./functions/logic.c");
  zxv_load("./functions/lookup.c");
  zxv_load("./functions/math.c");
  zxv_load("./functions/statistics.c");
  zxv_load("./functions/table.c");
  zxv_load("./functions/text.c");
  zxv_export("calculate", zxv_callback(calculate));
  zxv_export("calculateArray", zxv_callback(calculate_array));
}
