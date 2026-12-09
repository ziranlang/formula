#ifndef ZIRAN_FORMULA_H
#define ZIRAN_FORMULA_H

#include "zx/runtime.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { FORMULA_MAX_ROWS = 16777216, FORMULA_MAX_COLUMNS = 16384 };

typedef struct {
  long row, column;
  bool fixed_row, fixed_column;
} FormulaCorner;

/* A cell or range reference found in formula text. Offsets are UTF-16 code
   units. The sheet name span is empty when the reference has no prefix;
   a quoted name keeps its doubled quotes inside the span. */
typedef struct {
  size_t start, end, corner_start;
  size_t sheet_start, sheet_end;
  bool has_sheet, quoted_sheet, range;
  FormulaCorner first, second;
} FormulaReference;

bool formula_find_reference(const uint16_t *text, size_t length, size_t from,
                            FormulaReference *reference);

bool formula_sheet_matches(const uint16_t *text, const FormulaReference *reference,
                           const uint16_t *name, size_t name_length);

void zx_formula_reference_register(ZxRuntime *runtime);

void zx_formula_number_register(ZxRuntime *runtime);

#endif
