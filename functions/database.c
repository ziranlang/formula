#include "functions.h"

/* OpenFormula database functions. A field is a one-based position or a
 * column label. The criteria table may name the same column several times. */
static int32_t field_column(const View *table, Value field) {
  if (field.kind == FORMULA_NUMBER) {
    double position = field.as.number;
    return position >= 1 && position <= table->columns && position == floor(position)
               ? (int32_t)position - 1
               : -1;
  }
  if (field.kind == FORMULA_TEXT && field.length) {
    for (int32_t i = 0; i < table->columns; i++) {
      Value header = view_at(table, 0, i);
      if (header.kind == FORMULA_TEXT && formula_compare(&header, &field) == 0) {
        return i;
      }
    }
  }
  return -1;
}

typedef struct {
  int32_t column;
  Condition condition;
  bool prefix;
} Criterion;

/* Microsoft Excel DSUM, criteria examples. Plain text matches the beginning
 * of a field. An explicit equality, e.g. "=May", asks for a whole match. */
static int read_criteria(const View *table, const View *criteria, Criterion **out) {
  int32_t rows = criteria->rows - 1, columns = criteria->columns;
  if (rows < 1 || columns < 1) {
    return FORMULA_ERROR_VALUE;
  }
  if (rows > FORMULA_MATRIX_LIMIT / columns) {
    return FORMULA_ERROR_MEMORY;
  }
  Criterion *items =
      formula_allocate(table->context->arena, (size_t)rows * columns * sizeof *items);
  if (!items) {
    return FORMULA_ERROR_MEMORY;
  }
  for (int32_t c = 0; c < columns; c++) {
    Value header = view_at(criteria, 0, c);
    if (is_error(header)) {
      return header.error;
    }
    int32_t column = field_column(table, header);
    if (column < 0) {
      return FORMULA_ERROR_VALUE;
    }
    for (int32_t r = 0; r < rows; r++) {
      Criterion *item = &items[r * columns + c];
      Value input = view_at(criteria, r + 1, c);
      if (input.kind == FORMULA_EMPTY) {
        item->column = -1;
        continue;
      }
      item->column = column;
      item->condition = read_condition(table->context, input);
      item->prefix = item->condition.value.kind == FORMULA_TEXT && input.length &&
                     input.length == item->condition.value.length &&
                     !item->condition.pattern;
    }
  }
  *out = items;
  return FORMULA_ERROR_NONE;
}

/* Conditions across a row are joined by AND, the rows by OR. A record
 * satisfying multiple rows contributes only once. */
static bool record_matches(const View *table, int32_t row, const View *criteria,
                           const Criterion *items) {
  for (int32_t r = 1; r < criteria->rows; r++, items += criteria->columns) {
    bool match = true;
    for (int32_t c = 0; c < criteria->columns && match; c++) {
      const Criterion *item = &items[c];
      if (item->column < 0) {
        continue;
      }
      Value cell = view_at(table, row, item->column);
      if (item->prefix) {
        Value text = item->condition.value;
        match = cell.kind == FORMULA_TEXT && cell.length >= text.length &&
                formula_compare_text(cell.as.text, text.length, text.as.text,
                                     text.length) == 0;
      } else {
        match = meets(&item->condition, &cell);
      }
    }
    if (match) {
      return true;
    }
  }
  return false;
}

typedef enum {
  DB_AVERAGE,
  DB_COUNT,
  DB_COUNTA,
  DB_GET,
  DB_MAX,
  DB_MIN,
  DB_PRODUCT,
  DB_STDEV,
  DB_STDEVP,
  DB_SUM,
  DB_VAR,
  DB_VARP
} DatabaseOp;

/* OpenFormula DAVERAGE, DSUM, DVAR[P] and DSTDEV[P] use the same numeric
 * measures as their non-database counterparts after filtering. */
static Value database_measure(DatabaseOp op, Numbers numbers) {
  int32_t n = numbers.count;
  if (op == DB_SUM) {
    return value_number(sum_of(numbers.items, n));
  }
  int sample = op == DB_VAR || op == DB_STDEV;
  if (n <= sample) {
    return value_error(FORMULA_ERROR_DIVIDE);
  }
  double mean = mean_of(numbers.items, n);
  if (op == DB_AVERAGE) {
    return value_number(mean);
  }
  double variance = squares_around(numbers.items, n, mean) / (n - sample);
  return value_number(op == DB_STDEV || op == DB_STDEVP ? sqrt(variance) : variance);
}

static Value database(Call *call, DatabaseOp op) {
  View table, criteria;
  int error = view_of(call->context, call->args[0], &table);
  if (error) {
    return value_error(error);
  }
  if (table.rows < 1 || table.columns < 1) {
    return bad_value();
  }
  error = view_of(call->context, call->args[2], &criteria);
  if (error) {
    return value_error(error);
  }
  Value field = call->args[1];
  bool count_rows = (op == DB_COUNT || op == DB_COUNTA) &&
                    (field.kind == FORMULA_EMPTY || field.kind == FORMULA_MISSING);
  int32_t column = field_column(&table, field);
  if (!count_rows && column < 0) {
    return bad_value();
  }
  Criterion *items;
  error = read_criteria(&table, &criteria, &items);
  if (error) {
    return value_error(error);
  }

  Numbers numbers = {.arena = call->context->arena};
  Value found = bad_value();
  int32_t count = 0;
  double result = 0;
  for (int32_t r = 1; r < table.rows; r++) {
    if (!record_matches(&table, r, &criteria, items)) {
      continue;
    }
    if (count_rows) {
      count++;
      continue;
    }
    Value cell = view_at(&table, r, column);
    if (op == DB_GET) {
      if (count++) {
        return bad_number();
      }
      found = cell.kind == FORMULA_EMPTY ? value_number(0) : cell;
    } else if (op == DB_COUNT || op == DB_COUNTA) {
      count +=
          op == DB_COUNT ? cell.kind == FORMULA_NUMBER : cell.kind != FORMULA_EMPTY;
    } else if (is_error(cell)) {
      return cell;
    } else if (cell.kind == FORMULA_NUMBER) {
      double x = cell.as.number;
      if (op == DB_MIN || op == DB_MAX || op == DB_PRODUCT) {
        if (!count++) {
          result = x;
        } else if (op == DB_PRODUCT) {
          result *= x;
        } else if (op == DB_MIN) {
          result = fmin(result, x);
        } else {
          result = fmax(result, x);
        }
      } else if (!add_number(&numbers, x)) {
        return value_error(numbers.error);
      }
    }
  }
  if (op == DB_GET) {
    return found;
  }
  if (op == DB_COUNT || op == DB_COUNTA) {
    return value_number(count);
  }
  if (op == DB_MIN || op == DB_MAX || op == DB_PRODUCT) {
    return value_number(result);
  }
  return database_measure(op, numbers);
}

#define DATABASE(name, op)                                                             \
  static Value name(Call *call) {                                                      \
    return database(call, op);                                                         \
  }
DATABASE(run_daverage, DB_AVERAGE)
DATABASE(run_dcount, DB_COUNT)
DATABASE(run_dcounta, DB_COUNTA)
DATABASE(run_dget, DB_GET)
DATABASE(run_dmax, DB_MAX)
DATABASE(run_dmin, DB_MIN)
DATABASE(run_dproduct, DB_PRODUCT)
DATABASE(run_dstdev, DB_STDEV)
DATABASE(run_dstdevp, DB_STDEVP)
DATABASE(run_dsum, DB_SUM)
DATABASE(run_dvar, DB_VAR)
DATABASE(run_dvarp, DB_VARP)
#undef DATABASE

const FormulaFunction formula_database_functions[] = {
    {"DAVERAGE", "rvr", run_daverage, NULL, false},
    {"DCOUNT", "rvr", run_dcount, NULL, false},
    {"DCOUNTA", "rvr", run_dcounta, NULL, false},
    {"DGET", "rvr", run_dget, NULL, false},
    {"DMAX", "rvr", run_dmax, NULL, false},
    {"DMIN", "rvr", run_dmin, NULL, false},
    {"DPRODUCT", "rvr", run_dproduct, NULL, false},
    {"DSTDEV", "rvr", run_dstdev, NULL, false},
    {"DSTDEVP", "rvr", run_dstdevp, NULL, false},
    {"DSUM", "rvr", run_dsum, NULL, false},
    {"DVAR", "rvr", run_dvar, NULL, false},
    {"DVARP", "rvr", run_dvarp, NULL, false},
    {NULL, NULL, NULL, NULL, false}};
