#include "functions.h"

/* Finding values and places, OpenFormula 6.14. */

/* ---------------------------------------------------------------------- matching */

/* A line of values to search: a row or a column of a view. */
typedef struct {
  const View *view;
  bool across;
  /* The row or column of the view that the line is. */
  int32_t place;
  int32_t count;
} Line;

static Line line_of(const View *view, bool across, int32_t place) {
  Line line = {view, across, place, across ? view->columns : view->rows};
  return line;
}

static Value line_at(const Line *line, int32_t index) {
  return line->across ? view_at(line->view, line->place, index)
                      : view_at(line->view, index, line->place);
}

/* An empty cell looks for zero. */
static Value sought(Value value) {
  return value.kind == FORMULA_EMPTY || value.kind == FORMULA_MISSING ? value_number(0)
                                                                      : value;
}

/* Halves a sorted line to find the last value up to the one sought, or down to it
 * when DESCENDING. Values of another type do not take part. */
static int32_t find_sorted(const Line *line, const Value *wanted, bool descending) {
  int32_t low = 0, high = line->count - 1, found = -1;
  while (low <= high) {
    int32_t middle = low + (high - low) / 2, at = middle;
    Value value = line_at(line, at);
    while (value.kind != wanted->kind && at > low) {
      value = line_at(line, --at);
    }
    if (value.kind != wanted->kind) {
      low = middle + 1;
      continue;
    }
    int order = formula_compare(&value, wanted);
    if (descending ? order >= 0 : order <= 0) {
      found = at;
      low = middle + 1;
    } else {
      high = at - 1;
    }
  }
  return found;
}

static bool same_value(const Value *value, const Value *wanted, bool wild) {
  if (value->kind != wanted->kind) {
    return false;
  }
  if (wild) {
    return find_pattern(value->as.text, value->length, wanted->as.text, wanted->length,
                        0, true) == 0;
  }
  return formula_compare(value, wanted) == 0;
}

static int32_t find_exact(const Line *line, const Value *wanted, bool wild) {
  wild = wild && has_wildcards(wanted);
  for (int32_t i = 0; i < line->count; i++) {
    Value value = line_at(line, i);
    if (same_value(&value, wanted, wild)) {
      return i;
    }
  }
  return -1;
}

static Value look_up(Call *call, bool across) {
  View view;
  Value wanted = sought(call->args[0]);
  int error = view_of(call->context, call->args[1], &view);
  double position = floor(number_at(call, 2));
  if (error) {
    return value_error(error);
  }
  if (position < 1) {
    return bad_value();
  }
  if (position > (across ? view.rows : view.columns)) {
    return value_error(FORMULA_ERROR_REFERENCE);
  }
  Line line = line_of(&view, across, 0);
  int32_t found = logical_or(call, 3, true) ? find_sorted(&line, &wanted, false)
                                            : find_exact(&line, &wanted, true);
  /* The fifth argument asks for the place, counted from zero, as Gnumeric has
   * it. */
  if (logical_or(call, 4, false)) {
    return value_number(found);
  }
  if (found < 0) {
    return value_error(FORMULA_ERROR_MISSING);
  }
  int32_t other = (int32_t)position - 1;
  return across ? view_at(&view, other, found) : view_at(&view, found, other);
}

static Value run_vlookup(Call *call) {
  return look_up(call, false);
}

static Value run_hlookup(Call *call) {
  return look_up(call, true);
}

static Value run_match(Call *call) {
  View view;
  Value wanted = sought(call->args[0]);
  double kind = number_or(call, 2, 1);
  int error = view_of(call->context, call->args[1], &view);
  if (error || (view.rows > 1 && view.columns > 1)) {
    return value_error(error ? error : FORMULA_ERROR_MISSING);
  }
  Line line = line_of(&view, view.columns > 1, 0);
  int32_t found = kind == 0 ? find_exact(&line, &wanted, true)
                            : find_sorted(&line, &wanted, kind < 0);
  return found < 0 ? value_error(FORMULA_ERROR_MISSING) : value_number(found + 1.0);
}

static Value run_lookup(Call *call) {
  View view, results;
  /* An omitted lookup key selects a blank, distinct from numeric zero. */
  Value wanted = call->context->tree->nodes[call->nodes[0]].kind == NODE_MISSING
                     ? value_empty()
                     : sought(call->args[0]);
  int error = view_of(call->context, call->args[1], &view);
  if (error) {
    return value_error(error);
  }
  /* The longer side is searched, the first row when both are equal, and the
   * result comes from the last. */
  bool across = view.columns >= view.rows && view.columns > 1;
  Line line = line_of(&view, across, 0);
  int32_t found = find_sorted(&line, &wanted, false);
  if (found < 0) {
    return value_error(FORMULA_ERROR_MISSING);
  }
  if (!given(call, 2)) {
    return across ? view_at(&view, view.rows - 1, found)
                  : view_at(&view, found, view.columns - 1);
  }
  error = view_of(call->context, call->args[2], &results);
  if (error || (results.rows > 1 && results.columns > 1)) {
    return value_error(error ? error : FORMULA_ERROR_MISSING);
  }
  return found < results.rows * results.columns ? view_item(&results, found)
                                                : value_error(FORMULA_ERROR_MISSING);
}

/* The search of XLOOKUP and XMATCH. MODE is 0 for equal values, -1 or 1 to take
 * the next smaller or larger one and 2 for wildcards. */
static int32_t search_line(const Line *line, const Value *wanted, int mode,
                           bool from_end) {
  int32_t best = -1;
  Value best_value = value_empty();
  bool wild = mode == 2 && has_wildcards(wanted);
  for (int32_t step = 0; step < line->count; step++) {
    int32_t at = from_end ? line->count - 1 - step : step;
    Value value = line_at(line, at);
    if (same_value(&value, wanted, wild)) {
      return at;
    }
    if ((mode != 1 && mode != -1) || value.kind != wanted->kind) {
      continue;
    }
    int order = formula_compare(&value, wanted);
    int against = best < 0 ? 0 : formula_compare(&value, &best_value);
    if ((mode < 0 ? order < 0 : order > 0) &&
        (best < 0 || (mode < 0 ? against > 0 : against < 0))) {
      best = at;
      best_value = value;
    }
  }
  return best;
}

/* Microsoft Support, XLOOKUP and XMATCH. Search modes +/-2 bisect a
 * sorted vector. Keep the nearest candidate on the requested side as
 * the interval shrinks. A wildcard pattern has no sorted position. */
static int xsearch(Call *call, const Line *line, const Value *wanted, int option,
                   int32_t *found) {
  double mode = number_or(call, option, 0);
  double search = number_or(call, option + 1, 1);
  if ((mode != -1 && mode != 0 && mode != 1 && mode != 2) ||
      (search != -2 && search != -1 && search != 1 && search != 2)) {
    return FORMULA_ERROR_VALUE;
  }
  if (search == 1 || search == -1 || mode == 2 || wanted->kind == FORMULA_EMPTY) {
    *found = search_line(line, wanted, (int)mode, search < 0);
    return 0;
  }
  *found = -1;
  int32_t low = 0, high = line->count;
  while (low < high) {
    int32_t mid = low + (high - low) / 2;
    Value value = line_at(line, mid);
    if (is_error(value)) {
      return value.error;
    }
    /* Empty cells sort after populated cells in either direction. */
    if (value.kind == FORMULA_EMPTY) {
      high = mid;
      continue;
    }
    int order = formula_compare(&value, wanted);
    if (order == 0) {
      *found = mid;
      break;
    }
    if (value.kind == wanted->kind &&
        ((mode == -1 && order < 0) || (mode == 1 && order > 0))) {
      *found = mid;
    }
    if ((order < 0) == (search > 0)) {
      low = mid + 1;
    } else {
      high = mid;
    }
  }
  return 0;
}

static Value run_xmatch(Call *call) {
  View view;
  Value wanted = sought(call->args[0]);
  int error = view_of(call->context, call->args[1], &view);
  if (error || (view.rows > 1 && view.columns > 1)) {
    return value_error(error ? error : FORMULA_ERROR_VALUE);
  }
  Line line = line_of(&view, view.columns > 1, 0);
  int32_t found;
  error = xsearch(call, &line, &wanted, 2, &found);
  if (error) {
    return value_error(error);
  }
  return found < 0 ? value_error(FORMULA_ERROR_MISSING) : value_number(found + 1.0);
}

static Value run_xlookup(Call *call) {
  View view, results;
  /* An omitted lookup key selects a blank, distinct from numeric zero. */
  Value wanted = call->context->tree->nodes[call->nodes[0]].kind == NODE_MISSING
                     ? value_empty()
                     : sought(call->args[0]);
  int error = view_of(call->context, call->args[1], &view);
  error = error ? error : view_of(call->context, call->args[2], &results);
  if (error || (view.rows > 1 && view.columns > 1)) {
    return value_error(error ? error : FORMULA_ERROR_VALUE);
  }
  bool across = view.columns > 1;
  if (across ? results.columns != view.columns : results.rows != view.rows) {
    return bad_value();
  }
  Line line = line_of(&view, across, 0);
  int32_t found;
  error = xsearch(call, &line, &wanted, 4, &found);
  if (error) {
    return value_error(error);
  }
  if (found < 0) {
    return given(call, 3) ? formula_evaluate(call->context, call->nodes[3])
                          : value_error(FORMULA_ERROR_MISSING);
  }
  return across ? view_slice(&results, 0, found, results.rows, 1)
                : view_slice(&results, found, 0, 1, results.columns);
}

/* ------------------------------------------------------------------------ places */

static Value run_index(Call *call) {
  Value source = call->args[0];
  double area = floor(number_or(call, 3, 1));
  if (source.kind == FORMULA_REFERENCE) {
    if (!(area >= 1 && area <= source.as.areas->count)) {
      return value_error(FORMULA_ERROR_REFERENCE);
    }
    source =
        formula_reference_area(call->context, source.as.areas->areas[(int)area - 1]);
  } else if (area != 1) {
    return value_error(FORMULA_ERROR_REFERENCE);
  }
  View view;
  int error = is_error(source) ? source.error : view_of(call->context, source, &view);
  if (error) {
    return value_error(error);
  }
  double row = floor(number_or(call, 1, 0)), column = floor(number_or(call, 2, 0));
  if (call->count < 3 && view.rows == 1 && view.columns > 1) {
    column = row;
    row = 1;
  }
  if (row < 0 || column < 0) {
    return bad_value();
  }
  if (row > view.rows || column > view.columns) {
    return value_error(FORMULA_ERROR_REFERENCE);
  }
  return view_slice(&view, row ? (int32_t)row - 1 : 0, column ? (int32_t)column - 1 : 0,
                    row ? 1 : view.rows, column ? 1 : view.columns);
}

static Value run_offset(Call *call) {
  if (call->args[0].kind != FORMULA_REFERENCE) {
    return bad_value();
  }
  Area area = call->args[0].as.areas->areas[0];
  double height = truncate(number_or(call, 3, area.bottom - area.top + 1.0));
  double width = truncate(number_or(call, 4, area.right - area.left + 1.0));
  double top = area.top + truncate(number_or(call, 1, 0));
  double left = area.left + truncate(number_or(call, 2, 0));
  if (height == 0 || width == 0) {
    return value_error(FORMULA_ERROR_REFERENCE);
  }
  /* Negative sizes grow up and to the left. */
  top = height < 0 ? top + height + 1 : top;
  left = width < 0 ? left + width + 1 : left;
  double bottom = top + fabs(height) - 1, right = left + fabs(width) - 1;
  if (!(top >= 0 && left >= 0 && bottom < FORMULA_ROWS && right < FORMULA_COLUMNS)) {
    return value_error(FORMULA_ERROR_REFERENCE);
  }
  return formula_reference_area(call->context,
                                (Area){area.sheet, area.last_sheet, (int32_t)top,
                                       (int32_t)left, (int32_t)bottom, (int32_t)right});
}

/* One side of an R1C1 reference: R5, R[-2] or R alone for the own row. */
static bool read_side(const Value *text, size_t *at, char letter, int32_t own,
                      int32_t limit, int32_t *result) {
  const char *source = text->as.text;
  if (*at >= text->length || (source[*at] & ~32) != letter) {
    return false;
  }
  (*at)++;
  bool relative = *at < text->length && source[*at] == '[';
  *at += relative;
  bool negative = relative && *at < text->length && source[*at] == '-';
  *at += negative;
  double value = 0;
  int digits = 0;
  while (*at < text->length && source[*at] >= '0' && source[*at] <= '9' && digits < 9) {
    value = value * 10 + source[(*at)++] - '0';
    digits++;
  }
  if (relative && (*at >= text->length || source[(*at)++] != ']')) {
    return false;
  }
  value = relative || !digits ? own + (negative ? -value : value) : value - 1;
  *result = value >= 0 && value < limit ? (int32_t)value : -1;
  return *result >= 0;
}

static Value indirect_r1c1(Call *call, const Value *text) {
  const Context *context = call->context;
  Area area = {context->sheet, context->sheet, 0, 0, 0, 0};
  size_t at = 0;
  for (size_t i = 0; i < text->length; i++) {
    at = text->as.text[i] == '!' ? i + 1 : at;
  }
  if (at) {
    size_t from = 0, length = at - 1;
    if (length > 1 && text->as.text[0] == '\'' && text->as.text[length - 1] == '\'') {
      from = 1;
      length -= 2;
    }
    const FormulaHost *host = context->host;
    area.sheet = area.last_sheet =
        host->find_sheet
            ? host->find_sheet(host->state, text->as.text + from, (uint32_t)length)
            : -1;
  }
  bool valid = area.sheet >= 0 &&
               read_side(text, &at, 'R', context->row, FORMULA_ROWS, &area.top) &&
               read_side(text, &at, 'C', context->column, FORMULA_COLUMNS, &area.left);
  area.bottom = area.top;
  area.right = area.left;
  if (valid && at < text->length && text->as.text[at] == ':') {
    at++;
    valid = read_side(text, &at, 'R', context->row, FORMULA_ROWS, &area.bottom) &&
            read_side(text, &at, 'C', context->column, FORMULA_COLUMNS, &area.right);
  }
  if (!valid || at != text->length || area.bottom < area.top ||
      area.right < area.left) {
    return value_error(FORMULA_ERROR_REFERENCE);
  }
  return formula_reference_area(call->context, area);
}

static Value run_indirect(Call *call) {
  const Value *text = &call->args[0];
  if (!logical_or(call, 1, true)) {
    return indirect_r1c1(call, text);
  }
  FormulaText out = {call->context->arena, NULL, 0, 0, false};
  formula_append(&out, "=", 1);
  append_value(&out, *text);
  FormulaTree *tree = out.failed ? NULL : formula_parse(out.text, out.length);
  if (!tree) {
    return value_error(FORMULA_ERROR_REFERENCE);
  }
  int kind = tree->nodes[tree->root].kind;
  Value value = value_error(FORMULA_ERROR_REFERENCE);
  if (kind == NODE_REFERENCE || kind == NODE_NAME) {
    /* The text counts from A1, as nobody moved it. */
    Context inner = *call->context;
    inner.tree = tree;
    inner.row_shift = inner.column_shift = 0;
    inner.depth++;
    value = formula_evaluate(&inner, tree->root);
  }
  formula_tree_free(tree);
  return value.kind == FORMULA_REFERENCE ? value : value_error(FORMULA_ERROR_REFERENCE);
}

static void append_whole(FormulaText *out, double value) {
  char digits[FORMULA_NUMBER_TEXT];
  formula_append(out, digits, (size_t)formula_number_text(value, digits));
}

static Value run_address(Call *call) {
  double row = floor(number_at(call, 0)), column = floor(number_at(call, 1));
  int fixed = choice_or(call, 2, 1);
  bool fixed_row = fixed == 1 || fixed == 2, fixed_column = fixed == 1 || fixed == 3;
  FormulaText out = {call->context->arena, NULL, 0, 0, false};
  if (!(row >= 1 && row <= FORMULA_ROWS && column >= 1 && column <= FORMULA_COLUMNS) ||
      fixed < 1 || fixed > 4) {
    return bad_value();
  }
  if (given(call, 4)) {
    if (call->args[4].length) {
      formula_append_sheet(&out, call->args[4].as.text, call->args[4].length);
    }
    formula_append(&out, "!", 1);
  }
  if (logical_or(call, 3, true)) {
    formula_append(&out, "$", fixed_column);
    formula_append_column(&out, (int32_t)column - 1);
    formula_append(&out, "$", fixed_row);
    append_whole(&out, row);
    return finish_text(&out);
  }
  formula_append(&out, fixed_row ? "R" : "R[", fixed_row ? 1 : 2);
  append_whole(&out, row);
  formula_append(&out, fixed_row ? "C" : "]C", fixed_row ? 1 : 2);
  formula_append(&out, "[", !fixed_column);
  append_whole(&out, column);
  formula_append(&out, "]", !fixed_column);
  return finish_text(&out);
}

/* Consecutive numbers, down or across. */
static Value count_from(Call *call, double first, int32_t count, bool across) {
  if (count == 1) {
    return value_number(first);
  }
  Matrix *matrix =
      formula_matrix(call->context->arena, across ? 1 : count, across ? count : 1);
  for (int32_t i = 0; matrix && i < count; i++) {
    matrix->values[i] = value_number(first + i);
  }
  return value_matrix(matrix);
}

static Value place(Call *call, bool across) {
  const Context *context = call->context;
  if (!given(call, 0)) {
    return value_number((across ? context->column : context->row) + 1.0);
  }
  if (call->args[0].kind != FORMULA_REFERENCE || call->args[0].as.areas->count != 1) {
    return bad_value();
  }
  Area area = formula_clip(call->context, call->args[0].as.areas->areas[0]);
  return across ? count_from(call, area.left + 1.0, area.right - area.left + 1, true)
                : count_from(call, area.top + 1.0, area.bottom - area.top + 1, false);
}

static Value run_row(Call *call) {
  return place(call, false);
}

static Value run_column(Call *call) {
  return place(call, true);
}

static Value extent(Call *call, bool across) {
  const Value *value = &call->args[0];
  if (value->kind == FORMULA_REFERENCE) {
    const Area *area = value->as.areas->areas;
    if (value->as.areas->count != 1) {
      return value_error(FORMULA_ERROR_REFERENCE);
    }
    return value_number(across ? area->right - area->left + 1.0
                               : area->bottom - area->top + 1.0);
  }
  if (value->kind == FORMULA_MATRIX) {
    return value_number(across ? value->as.matrix->columns : value->as.matrix->rows);
  }
  return value_number(1);
}

static Value run_rows(Call *call) {
  return extent(call, false);
}

static Value run_columns(Call *call) {
  return extent(call, true);
}

static Value run_areas(Call *call) {
  return call->args[0].kind == FORMULA_REFERENCE
             ? value_number(call->args[0].as.areas->count)
             : bad_value();
}

static Value run_columnnumber(Call *call) {
  const Value *text = &call->args[0];
  double column = 0;
  for (uint32_t i = 0; i < text->length; i++) {
    int letter = text->as.text[i] & ~32;
    if (letter < 'A' || letter > 'Z' || column > FORMULA_COLUMNS) {
      return bad_value();
    }
    column = column * 26 + letter - 'A' + 1;
  }
  return column >= 1 && column <= FORMULA_COLUMNS ? value_number(column) : bad_value();
}

static Value run_sheet(Call *call) {
  const FormulaHost *host = call->context->host;
  if (!given(call, 0)) {
    return value_number(call->context->sheet + 1.0);
  }
  const Value *value = &call->args[0];
  if (value->kind == FORMULA_REFERENCE) {
    return value_number(value->as.areas->areas[0].sheet + 1.0);
  }
  if (value->kind != FORMULA_TEXT) {
    return bad_value();
  }
  int32_t sheet = host->find_sheet
                      ? host->find_sheet(host->state, value->as.text, value->length)
                      : -1;
  return sheet < 0 ? value_error(FORMULA_ERROR_MISSING) : value_number(sheet + 1.0);
}

static Value run_sheets(Call *call) {
  const FormulaHost *host = call->context->host;
  if (given(call, 0)) {
    if (call->args[0].kind != FORMULA_REFERENCE) {
      return bad_value();
    }
    const Area *area = call->args[0].as.areas->areas;
    return value_number(area->last_sheet - area->sheet + 1.0);
  }
  return value_number(host->sheet_count ? host->sheet_count(host->state) : 1);
}

/* ------------------------------------------------------------------------ shapes */

static Value run_transpose(Call *call) {
  Value value = formula_as_matrix(call->context, call->args[0]);
  if (is_error(value)) {
    return value;
  }
  const Matrix *matrix = value.as.matrix;
  Matrix *result = formula_matrix(call->context->arena, matrix->columns, matrix->rows);
  if (!result) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  Value *out = result->values;
  for (int32_t row = 0; row < result->rows; row++) {
    for (int32_t column = 0; column < result->columns; column++) {
      *out++ = matrix_at(matrix, column, row);
    }
  }
  return value_matrix(result);
}

static Value run_flip(Call *call) {
  Value value = formula_as_matrix(call->context, call->args[0]);
  bool down = logical_or(call, 1, true);
  if (is_error(value)) {
    return value;
  }
  const Matrix *matrix = value.as.matrix;
  Matrix *result = formula_matrix(call->context->arena, matrix->rows, matrix->columns);
  if (!result) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  Value *out = result->values;
  for (int32_t row = 0; row < matrix->rows; row++) {
    for (int32_t column = 0; column < matrix->columns; column++) {
      *out++ = down ? matrix_at(matrix, matrix->rows - 1 - row, column)
                    : matrix_at(matrix, row, matrix->columns - 1 - column);
    }
  }
  return value_matrix(result);
}

/* The numbers of a range in one column, the largest first unless the second
 * argument is 1. */
static Value run_sort(Call *call) {
  Numbers numbers = numbers_from(call, 0, 1, false);
  double order = number_or(call, 1, 0);
  if (numbers.error || numbers.count == 0) {
    return value_error(numbers.error ? numbers.error : FORMULA_ERROR_VALUE);
  }
  if (order != 0 && order != 1) {
    return bad_value();
  }
  sort_numbers(numbers.items, numbers.count);
  Matrix *matrix = formula_matrix(call->context->arena, numbers.count, 1);
  for (int32_t i = 0; matrix && i < numbers.count; i++) {
    matrix->values[i] =
        value_number(numbers.items[order == 1 ? i : numbers.count - 1 - i]);
  }
  return value_matrix(matrix);
}

static bool same_lines(const Matrix *matrix, bool across, int32_t a, int32_t b) {
  int32_t length = across ? matrix->rows : matrix->columns;
  for (int32_t i = 0; i < length; i++) {
    Value x = across ? matrix_at(matrix, i, a) : matrix_at(matrix, a, i);
    Value y = across ? matrix_at(matrix, i, b) : matrix_at(matrix, b, i);
    if (x.kind != y.kind ||
        (x.kind == FORMULA_ERROR ? x.error != y.error : formula_compare(&x, &y) != 0)) {
      return false;
    }
  }
  return true;
}

/* The different rows, or columns, in the order they come first. */
static Value run_unique(Call *call) {
  Value value = formula_as_matrix(call->context, call->args[0]);
  bool across = logical_or(call, 1, false), once = logical_or(call, 2, false);
  if (is_error(value)) {
    return value;
  }
  const Matrix *matrix = value.as.matrix;
  FormulaArena *arena = call->context->arena;
  int32_t lines = across ? matrix->columns : matrix->rows, kept = 0;
  int32_t *first = formula_allocate(arena, (size_t)lines * sizeof *first);
  int32_t *times = formula_allocate(arena, (size_t)lines * sizeof *times);
  if (!first || !times) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  for (int32_t line = 0; line < lines; line++) {
    int32_t at = 0;
    while (at < kept && !same_lines(matrix, across, first[at], line)) {
      at++;
    }
    if (at == kept) {
      first[kept] = line;
      times[kept++] = 0;
    }
    times[at]++;
  }
  int32_t count = 0;
  for (int32_t i = 0; i < kept; i++) {
    if (!once || times[i] == 1) {
      first[count++] = first[i];
    }
  }
  if (!count) {
    return value_error(FORMULA_ERROR_MISSING);
  }
  Matrix *result = formula_matrix(arena, across ? matrix->rows : count,
                                  across ? count : matrix->columns);
  if (!result) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  Value *out = result->values;
  for (int32_t row = 0; row < result->rows; row++) {
    for (int32_t column = 0; column < result->columns; column++) {
      *out++ = across ? matrix_at(matrix, row, first[column])
                      : matrix_at(matrix, first[row], column);
    }
  }
  return value_matrix(result);
}

/* Microsoft Excel FILTER. A vertical include vector selects rows. */
static Value run_filter(Call *call) {
  View source, mask;
  int error = view_of(call->context, call->args[0], &source);
  if (!error) {
    error = view_of(call->context, call->args[1], &mask);
  }
  if (error) {
    return value_error(error);
  }
  bool rows = mask.columns == 1 && mask.rows == source.rows;
  if (!rows && !(mask.rows == 1 && mask.columns == source.columns)) {
    return bad_value();
  }
  int32_t size = rows ? mask.rows : mask.columns, count = 0;
  FormulaArena *arena = call->context->arena;
  int32_t *indices = formula_allocate(arena, (size_t)size * sizeof *indices);
  if (!indices) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  for (int32_t i = 0; i < size; i++) {
    Value test = formula_to_logical(view_at(&mask, rows ? i : 0, rows ? 0 : i));
    if (is_error(test)) {
      return test;
    }
    if (test.as.logical) {
      indices[count++] = i;
    }
  }
  if (!count) {
    return given(call, 2) ? formula_evaluate(call->context, call->nodes[2])
                          : value_error(FORMULA_ERROR_CALC);
  }
  Matrix *result =
      formula_matrix(arena, rows ? count : source.rows, rows ? source.columns : count);
  if (!result) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  Value *out = result->values;
  for (int32_t row = 0; row < result->rows; row++) {
    for (int32_t column = 0; column < result->columns; column++) {
      *out++ = sought(
          view_at(&source, rows ? indices[row] : row, rows ? column : indices[column]));
    }
  }
  return value_matrix(result);
}

static Value run_simtable(Call *call) {
  return call->args[0];
}

/* Excel GETPIVOTDATA(data_field, pivot_table, field, item, ...). The
 * two-argument Gnumeric form places the table reference first. Only the
 * host knows which cells belong to a pivot, including filtered totals. */
static Value pivot_data(Call *call) {
  if (call->count % 2) {
    return value_error(FORMULA_ERROR_MISSING);
  }
  Context *context = call->context;
  const FormulaHost *host = context->host;
  int table = 1;
  if (call->count == 2 && call->args[0].kind == FORMULA_REFERENCE &&
      call->args[1].kind != FORMULA_REFERENCE) {
    table = 0;
  }
  Value ref = call->args[table];
  if (ref.kind != FORMULA_REFERENCE || ref.as.areas->count != 1) {
    return value_error(FORMULA_ERROR_REFERENCE);
  }
  const Area *area = ref.as.areas->areas;
  Value measure = formula_scalar(context, call->args[1 - table]);
  if (is_error(measure)) {
    return measure;
  }
  int32_t row, column;
  if (measure.kind != FORMULA_TEXT || area->sheet != area->last_sheet ||
      !host->pivot || !host->pivot(host->state, area, &measure, call->args + 2,
                                 (call->count - 2) / 2, &row, &column)) {
    return value_error(FORMULA_ERROR_REFERENCE);
  }
  Value result = formula_cell(context, area->sheet, row, column);
  return result.kind == FORMULA_EMPTY ? value_error(FORMULA_ERROR_REFERENCE) : result;
}

const FormulaFunction formula_lookup_functions[] = {
    {"GETPIVOTDATA", "rr*vv", pivot_data, NULL, true},
    {"ADDRESS", "nn|nbs", run_address, NULL, false},
    {"AREAS", "r", run_areas, NULL, false},
    {"COLUMN", "|r", run_column, NULL, false},
    {"COLUMNNUMBER", "s", run_columnnumber, NULL, false},
    {"COLUMNS", "r", run_columns, NULL, false},
    {"FILTER", "mm|l", run_filter, NULL, false},
    {"FLIP", "m|b", run_flip, NULL, false},
    {"HLOOKUP", "vmn|bb", run_hlookup, NULL, false},
    {"INDEX", "m|nnn", run_index, NULL, false},
    {"INDIRECT", "s|b", run_indirect, NULL, true},
    {"LOOKUP", "vm|m", run_lookup, NULL, false},
    {"MATCH", "vm|n", run_match, NULL, false},
    {"MULTIPLE.OPERATIONS", "rrv|rv", formula_multiple_operations, NULL, true},
    {"OFFSET", "rnn|nn", run_offset, NULL, true},
    {"ROW", "|r", run_row, NULL, false},
    {"ROWS", "r", run_rows, NULL, false},
    {"SHEET", "|r", run_sheet, NULL, false},
    {"SHEETS", "|r", run_sheets, NULL, false},
    {"SIMTABLE", "v*v", run_simtable, NULL, false},
    {"SORT", "m|n", run_sort, NULL, false},
    {"TRANSPOSE", "m", run_transpose, NULL, false},
    {"UNIQUE", "m|bb", run_unique, NULL, false},
    {"VLOOKUP", "vmn|bb", run_vlookup, NULL, false},
    {"XLOOKUP", "vmm|lnn", run_xlookup, NULL, false},
    {"XMATCH", "vm|nn", run_xmatch, NULL, false},
    {NULL, NULL, NULL, NULL, false}};
