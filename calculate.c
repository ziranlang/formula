#include <stdlib.h>
#include <string.h>
#include <ziran_value.h>

#include "dates.h"
#include "engine.h"

/* The engine for programs in every language: calculates one formula over cells
 * that a function supplies. Errors in cells and results are records with the
 * error's name, so that they never pass for text. */

typedef struct Run {
  zx_value cells;
  FormulaArena arena;
  FormulaTree *tree;
  bool array;
  /* Names of other sheets in the order the formula asks for them. The formula's own
   * sheet is number 0. */
  const char **sheets;
  int32_t sheet_count, sheet_room;
  struct Run *outer;
} Run;

/* The calculation in progress. A cell may calculate a formula of its own. */
static Run *current;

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
  Run *run = state;
  if (!zxv_truth(run->cells)) {
    FormulaValue empty;
    memset(&empty, 0, sizeof empty);
    return empty;
  }
  zx_value value = sheet > 0
                       ? zxv_call3(run->cells, zxv_number(row), zxv_number(column),
                                   zxv_string(run->sheets[sheet - 1]))
                       : zxv_call2(run->cells, zxv_number(row), zxv_number(column));
  return to_value(value, &run->arena);
}

static int32_t find_sheet(void *state, const char *name, uint32_t length) {
  Run *run = state;
  for (int32_t at = 0; at < run->sheet_count; at++) {
    if (!formula_compare_text(run->sheets[at], strlen(run->sheets[at]), name, length)) {
      return at + 1;
    }
  }
  if (run->sheet_count == run->sheet_room) {
    int32_t room = run->sheet_room ? run->sheet_room * 2 : 8;
    const char **sheets =
        formula_allocate(&run->arena, (size_t)room * sizeof(const char *));
    if (!sheets) {
      return -1;
    }
    for (int32_t at = 0; at < run->sheet_count; at++) {
      sheets[at] = run->sheets[at];
    }
    run->sheets = sheets;
    run->sheet_room = room;
  }
  char *copy = formula_allocate(&run->arena, (size_t)length + 1);
  if (!copy) {
    return -1;
  }
  memcpy(copy, name, length);
  copy[length] = 0;
  run->sheets[run->sheet_count++] = copy;
  return run->sheet_count;
}

/* Jan:Mar!A1 needs the order of the sheets, which only a document knows. */
static bool spans_sheets(const FormulaTree *tree) {
  for (int32_t at = 0; at < tree->reference_count; at++) {
    const FormulaReference *reference = &tree->references[at];
    if (formula_compare_text(tree->strings + reference->sheet, reference->sheet_length,
                             tree->strings + reference->last_sheet,
                             reference->last_sheet_length)) {
      return true;
    }
  }
  return false;
}

static double field(zx_value local, const char *name) {
  return zxv_as_number(zxv_get(local, zxv_string(name)));
}

/* Local time as a serial day. */
static double now(void *state) {
  zx_value local = zxv_local_time(floor(zxv_now() / 1000));
  (void)state;
  double day = formula_serial((int)field(local, "year"), (int)field(local, "month"),
                              (int)field(local, "day"), false);
  return day + (field(local, "hour") * 3600 + field(local, "minute") * 60 +
                field(local, "second")) /
                   86400;
}

/* The host counts minutes behind UTC. */
static double zone(void *state, double serial) {
  double seconds = floor((serial - FORMULA_DAYS_TO_1970) * 86400);
  (void)state;
  return -field(zxv_local_time(seconds), "offset");
}

/* 52 random bits as a number in [0, 1). */
static double random_number(void *state) {
  zx_value digits = zxv_random_id();
  double number = 0;
  (void)state;
  for (int at = 0; at < 13; at++) {
    int digit = (int)zxv_char_code(digits, at);
    number = number * 16 + (digit <= '9' ? digit - '0' : digit - 'a' + 10);
  }
  return number / 4503599627370496.0;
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

static zx_value from_result(const FormulaValue *value) {
  if (value->kind != FORMULA_MATRIX) {
    return from_value(value);
  }
  const FormulaMatrix *matrix = value->as.matrix;
  zx_value result = zxv_array();
  for (int32_t row = 0; row < matrix->rows; row++) {
    zx_value line = zxv_array();
    for (int32_t column = 0; column < matrix->columns; column++) {
      zxv_append(line, from_value(&matrix->values[row * matrix->columns + column]));
    }
    zxv_append(result, line);
  }
  return result;
}

static zx_value run_current(zx_value state, zx_value arguments) {
  Run *run = current;
  FormulaHost host;
  FormulaContext context;
  (void)state;
  (void)arguments;
  memset(&host, 0, sizeof host);
  memset(&context, 0, sizeof context);
  host.state = run;
  host.cell = read_cell;
  host.find_sheet = find_sheet;
  host.now = now;
  host.zone = zone;
  host.random = random_number;
  context.host = &host;
  context.arena = &run->arena;
  context.tree = run->tree;
  context.array = run->array;
  FormulaValue value = formula_calculate(&context);
  return from_result(&value);
}

static zx_value run(zx_value formula, zx_value cells, bool array) {
  Run run;
  memset(&run, 0, sizeof run);
  run.cells = cells;
  run.array = array;
  run.tree = read_formula(formula);
  if (spans_sheets(run.tree)) {
    formula_tree_free(run.tree);
    return zxv_record("error", zxv_string(formula_error_text(FORMULA_ERROR_REFERENCE)));
  }
  /* An exception from CELLS passes on after the memory is free. */
  run.outer = current;
  current = &run;
  zx_value outcome = zxv_protect(zxv_bind(run_current, zxv_undefined()));
  current = run.outer;
  formula_arena_free(&run.arena);
  formula_tree_free(run.tree);
  zx_value result = zxv_get(outcome, zxv_number(1));
  if (!zxv_truth(zxv_get(outcome, zxv_number(0)))) {
    zxv_throw(result);
  }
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
      "export type FormulaCells = (row: number, column: number, sheet?: string) => "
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
  zxv_load("./functions/cashflow.c");
  zxv_load("./functions/collect.c");
  zxv_load("./functions/condition.c");
  zxv_load("./functions/dates.c");
  zxv_load("./functions/depreciation.c");
  zxv_load("./functions/gamma.c");
  zxv_load("./functions/information.c");
  zxv_load("./functions/known.c");
  zxv_load("./functions/loans.c");
  zxv_load("./functions/logic.c");
  zxv_load("./functions/lookup.c");
  zxv_load("./functions/math.c");
  zxv_load("./functions/statistics.c");
  zxv_load("./functions/conversions.c");
  zxv_load("./functions/distributions.c");
  zxv_load("./functions/matrices.c");
  zxv_load("./functions/database.c");
  zxv_load("./functions/complex.c");
  zxv_load("./functions/bonds.c");
  zxv_load("./functions/arithmetic.c");
  zxv_load("./functions/bessel.c");
  zxv_load("./functions/options.c");
  zxv_load("./functions/random.c");
  zxv_load("./functions/special.c");
  zxv_load("./functions/traffic.c");
  zxv_load("./functions/algebra.c");
  zxv_load("./functions/densities.c");
  zxv_load("./functions/normality.c");
  zxv_load("./functions/signals.c");
  zxv_load("./functions/table.c");
  zxv_load("./functions/text.c");
  zxv_export("calculate", zxv_callback(calculate));
  zxv_export("calculateArray", zxv_callback(calculate_array));
}
