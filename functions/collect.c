#include "functions.h"

#include "../../math/sum.h"

/* Reads the values of ranges, arrays and lists of arguments. */

typedef struct {
  Context *context;
  Visit visit;
  void *state;
  bool stopped;
} CellVisitor;

static bool visit_cell(void *state, int32_t row, int32_t column, const Value *value) {
  CellVisitor *visitor = state;
  (void)row;
  (void)column;
  formula_notice(visitor->context, value);
  if (value->kind != FORMULA_EMPTY) {
    visitor->stopped = !visitor->visit(visitor->state, value, false);
  }
  return !visitor->stopped;
}

static bool visit_area(Context *context, const Area *whole, CellVisitor *visitor) {
  const FormulaHost *host = context->host;
  Area area = formula_clip(context, *whole);
  for (int32_t sheet = area.sheet; sheet <= area.last_sheet; sheet++) {
    if (host->each) {
      host->each(host->state, sheet, &area, visit_cell, visitor);
    } else {
      for (int32_t row = area.top; row <= area.bottom; row++) {
        for (int32_t column = area.left; column <= area.right; column++) {
          Value value = formula_cell(context, sheet, row, column);
          if (!visit_cell(visitor, row, column, &value)) {
            return false;
          }
        }
      }
    }
    if (visitor->stopped) {
      return false;
    }
  }
  return true;
}

void each_value(Call *call, int first, int end, Visit visit, void *state) {
  CellVisitor visitor = {call->context, visit, state, false};
  for (int i = first; i < end && i < call->count; i++) {
    const Value *value = &call->args[i];
    if (value->kind == FORMULA_REFERENCE) {
      for (int32_t j = 0; j < value->as.areas->count; j++) {
        if (!visit_area(call->context, &value->as.areas->areas[j], &visitor)) {
          return;
        }
      }
    } else if (value->kind == FORMULA_MATRIX) {
      const Matrix *matrix = value->as.matrix;
      size_t count = (size_t)matrix->rows * (size_t)matrix->columns;
      for (size_t j = 0; j < count; j++) {
        if (matrix->values[j].kind != FORMULA_EMPTY &&
            !visit(state, &matrix->values[j], false)) {
          return;
        }
      }
    } else if (value->kind != FORMULA_MISSING && value->kind != FORMULA_EMPTY &&
               !visit(state, value, true)) {
      return;
    }
  }
}

bool add_number(Numbers *numbers, double value) {
  if (numbers->count == numbers->room) {
    int32_t room = numbers->room ? numbers->room * 2 : 32;
    double *larger =
        room > FORMULA_MATRIX_LIMIT * 2
            ? NULL
            : formula_allocate(numbers->arena, (size_t)room * sizeof *larger);
    if (!larger) {
      numbers->error = FORMULA_ERROR_MEMORY;
      return false;
    }
    if (numbers->count) {
      memcpy(larger, numbers->items, (size_t)numbers->count * sizeof *larger);
    }
    numbers->items = larger;
    numbers->room = room;
  }
  numbers->items[numbers->count++] = value;
  return true;
}

static bool collect_number(void *state, const Value *value, bool direct) {
  Numbers *numbers = state;
  (void)direct;
  if (value->kind == FORMULA_NUMBER) {
    return add_number(numbers, value->as.number);
  }
  if (value->kind == FORMULA_ERROR) {
    numbers->error = value->error;
    return false;
  }
  if (numbers->all) {
    return add_number(numbers, value->kind == FORMULA_LOGICAL && value->as.logical);
  }
  return true;
}

Numbers numbers_from(Call *call, int first, int end, bool all) {
  Numbers numbers = {NULL, 0, 0, 0, call->context->arena, all};
  each_value(call, first, end, collect_number, &numbers);
  return numbers;
}

int number_pairs(Call *call, int left, int right, int mismatch, Numbers *first,
                 Numbers *second) {
  Numbers none = {NULL, 0, 0, 0, call->context->arena, false};
  *first = *second = none;
  Value x = formula_as_matrix(call->context, call->args[left]);
  Value y = formula_as_matrix(call->context, call->args[right]);
  if (is_error(x) || is_error(y)) {
    return is_error(x) ? x.error : y.error;
  }
  const Matrix *a = x.as.matrix, *b = y.as.matrix;
  size_t count = (size_t)a->rows * (size_t)a->columns;
  if (count != (size_t)b->rows * (size_t)b->columns) {
    return mismatch;
  }
  for (size_t i = 0; i < count; i++) {
    const Value *p = &a->values[i], *q = &b->values[i];
    if (p->kind == FORMULA_ERROR || q->kind == FORMULA_ERROR) {
      return p->kind == FORMULA_ERROR ? p->error : q->error;
    }
    if (p->kind == FORMULA_NUMBER && q->kind == FORMULA_NUMBER &&
        !(add_number(first, p->as.number) && add_number(second, q->as.number))) {
      return FORMULA_ERROR_MEMORY;
    }
  }
  return FORMULA_ERROR_NONE;
}

double sum_of(const double *items, int32_t count) {
  ZiranSum sum;
  if (count < 3) {
    return count == 0 ? 0 : count == 1 ? items[0] : items[0] + items[1];
  }
  ziran_sum_init(&sum);
  for (int32_t i = 0; i < count; i++) {
    if (!ziran_sum_add(&sum, items[i])) {
      return NAN;
    }
  }
  return ziran_sum_result(&sum, 0);
}

double mean_of(const double *items, int32_t count) {
  return sum_of(items, count) / count;
}

/* The sum of squared distances from the mean, corrected for the rounding of the
 * mean (T. Chan, G. Golub, R. LeVeque, The American Statistician 37, 1983). */
double squares_around(const double *items, int32_t count, double mean) {
  ZiranSum squares, rests;
  ziran_sum_init(&squares);
  ziran_sum_init(&rests);
  for (int32_t i = 0; i < count; i++) {
    double rest = items[i] - mean;
    if (!ziran_sum_add(&squares, rest * rest)) {
      return HUGE_VAL;
    }
    ziran_sum_add(&rests, rest);
  }
  double drift = ziran_sum_result(&rests, 0);
  return ziran_sum_result(&squares, 0) - drift * drift / count;
}

static int by_size(const void *left, const void *right) {
  double a = *(const double *)left, b = *(const double *)right;
  return a < b ? -1 : a > b;
}

void sort_numbers(double *items, int32_t count) {
  if (count > 1) {
    qsort(items, (size_t)count, sizeof *items, by_size);
  }
}

/* ----------------------------------------------------------------------- views */

int view_of(Context *context, Value value, View *view) {
  memset(view, 0, sizeof *view);
  view->context = context;
  if (value.kind == FORMULA_REFERENCE) {
    const Area *area = value.as.areas->areas;
    if (value.as.areas->count != 1 || area->sheet != area->last_sheet) {
      return FORMULA_ERROR_VALUE;
    }
    view->area = formula_clip(context, *area);
    view->rows = view->area.bottom - view->area.top + 1;
    view->columns = view->area.right - view->area.left + 1;
    return FORMULA_ERROR_NONE;
  }
  value =
      formula_as_matrix(context, value.kind == FORMULA_MISSING ? value_empty() : value);
  if (is_error(value)) {
    return value.error;
  }
  view->matrix = value.as.matrix;
  view->rows = view->matrix->rows;
  view->columns = view->matrix->columns;
  return FORMULA_ERROR_NONE;
}

Value view_at(const View *view, int32_t row, int32_t column) {
  return view->matrix ? matrix_at(view->matrix, row, column)
                      : formula_cell(view->context, view->area.sheet,
                                     view->area.top + row, view->area.left + column);
}

Value view_slice(const View *view, int32_t row, int32_t column, int32_t rows,
                 int32_t columns) {
  if (!view->matrix) {
    Area area = view->area;
    area.top += row;
    area.left += column;
    area.bottom = area.top + rows - 1;
    area.right = area.left + columns - 1;
    return formula_reference_area(view->context, area);
  }
  if (rows == 1 && columns == 1) {
    return matrix_at(view->matrix, row, column);
  }
  Matrix *matrix = formula_matrix(view->context->arena, rows, columns);
  if (!matrix) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  for (int32_t i = 0; i < rows * columns; i++) {
    matrix->values[i] =
        matrix_at(view->matrix, row + i / columns, column + i % columns);
  }
  return value_matrix(matrix);
}
