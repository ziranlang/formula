#ifndef ZIRAN_FORMULA_REFERENCE_H
#define ZIRAN_FORMULA_REFERENCE_H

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

#endif
