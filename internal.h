#ifndef ZIRAN_FORMULA_INTERNAL_H
#define ZIRAN_FORMULA_INTERNAL_H

/* Shared by the parser, the evaluator and the functions. */

#include "engine.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef FormulaValue Value;
typedef FormulaMatrix Matrix;
typedef FormulaArea Area;
typedef FormulaAreas Areas;
typedef FormulaCall Call;
typedef FormulaContext Context;

typedef struct FormulaBinding {
  const struct FormulaBinding *previous;
  const char *name;
  uint32_t length;
  Value value;
} Binding;

typedef enum {
  NODE_NUMBER,
  NODE_TEXT,
  NODE_LOGICAL,
  NODE_ERROR,
  NODE_ARRAY,
  NODE_REFERENCE,
  NODE_NAME,
  NODE_CALL,
  NODE_SIGN,
  NODE_PERCENT,
  NODE_BINARY,
  NODE_MISSING
} NodeKind;

struct FormulaNode {
  uint8_t kind;
  /* The operator of NODE_SIGN and NODE_BINARY, as in FormulaToken. */
  uint8_t mark;
  uint8_t error;
  bool logical;
  /* Children hang from FIRST and follow NEXT. -1 ends the list. */
  int32_t next, first, count;

  union {
    double number;

    struct {
      uint32_t start, length;
    } text;

    /* Constants of an array are children, row by row. */
    int32_t rows;
    int32_t reference;
  } as;

  /* NODE_CALL. NULL for an unknown name. */
  const FormulaFunction *function;
  /* NODE_NAME with a sheet: which reference holds it. */
  int32_t sheet;
};

struct FormulaCall {
  Context *context;
  const FormulaFunction *function;
  int count;
  Value *args;
  /* Nodes of the arguments, for those calculated on request. */
  const int32_t *nodes;
};

static inline Value value_empty(void) {
  Value value;
  memset(&value, 0, sizeof value);
  return value;
}

static inline Value value_number(double number) {
  Value value = value_empty();
  value.kind = FORMULA_NUMBER;
  value.as.number = number;
  return value;
}

static inline Value value_logical(bool logical) {
  Value value = value_empty();
  value.kind = FORMULA_LOGICAL;
  value.as.logical = logical;
  return value;
}

static inline Value value_error(int error) {
  Value value = value_empty();
  value.kind = FORMULA_ERROR;
  value.error = (uint8_t)error;
  return value;
}

/* The text has to outlive the value. */
static inline Value value_text(const char *text, size_t length) {
  Value value = value_empty();
  value.kind = FORMULA_TEXT;
  value.length = (uint32_t)length;
  value.as.text = text;
  return value;
}

static inline Value value_matrix(const Matrix *matrix) {
  if (!matrix) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  Value value = value_empty();
  value.kind = FORMULA_MATRIX;
  value.as.matrix = matrix;
  return value;
}

static inline bool is_error(Value value) {
  return value.kind == FORMULA_ERROR;
}

static inline bool is_finite(double value) {
  return value - value == 0;
}

/* conversions, value.c. Each returns an error or a value of the kind asked. */
Value formula_to_number(Context *context, Value value);
Value formula_to_text(Context *context, Value value);
Value formula_to_logical(Value value);
Value formula_copy_text(FormulaArena *arena, const char *text, size_t length);
FormulaCalendar formula_calendar(const Context *context);

/* evaluation, evaluate.c */
Value formula_evaluate(Context *context, int32_t node);
/* The one cell a reference stands for where a single value is needed. */
Value formula_scalar(Context *context, Value value);
Matrix *formula_matrix(FormulaArena *arena, int32_t rows, int32_t columns);
/* All values of a reference, matrix or single value. */
Value formula_as_matrix(Context *context, Value value);
Value formula_area_matrix(Context *context, const Area *area);
Area formula_clip(Context *context, Area area);
void formula_each(Context *context, int32_t sheet, const Area *area,
                  FormulaVisit visit, void *state);
Value formula_multiple_operations(Call *call);
Value formula_cell(Context *context, int32_t sheet, int32_t row, int32_t column);
/* Remembers that a value read from a cell is #UNSUPPORTED!. */
void formula_notice(Context *context, const Value *value);
Value formula_reference_area(Context *context, Area area);
Value formula_power(double base, double exponent);
Value formula_check(Value value);

static inline Value matrix_at(const Matrix *matrix, int32_t row, int32_t column) {
  return matrix->values[(size_t)row * (size_t)matrix->columns + (size_t)column];
}

/* An element where single rows, columns and values repeat, OpenFormula 3.3. */
static inline Value matrix_spread(const Matrix *matrix, int32_t row, int32_t column) {
  int32_t y = matrix->rows == 1 ? 0 : row, x = matrix->columns == 1 ? 0 : column;
  return y < matrix->rows && x < matrix->columns ? matrix_at(matrix, y, x)
                                                 : value_error(FORMULA_ERROR_MISSING);
}

#endif
