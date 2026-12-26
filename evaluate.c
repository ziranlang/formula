#include "internal.h"

/* Calculates a formula's tree for one cell. An error is a value like any other
 * and stops the operations that need the value it stands for. */

/* A name that uses itself stops here. */
enum { NAME_DEPTH = 64 };

/* ---------------------------------------------------------------------- areas */

/* OpenFormula MULTIPLE.OPERATIONS evaluates a model under one or two
 * substitutions. Only this invocation sees the inputs and memoized results.
 * A second visit before a result is ready is a circular reference. */
typedef struct TrialCell TrialCell;

struct TrialCell {
  TrialCell *next;
  int32_t sheet, row, column;
  Value value;
};

struct FormulaTrial {
  const struct FormulaTrial *outer;
  TrialCell inputs[2];
  int count;
  TrialCell *buckets[127];
};

static bool host_extent(const Context *context, int32_t *rows, int32_t *columns) {
  if (!context->host->extent) {
    return false;
  }
  *rows = *columns = 1;
  context->host->extent(context->host->state, rows, columns);
  for (const struct FormulaTrial *t = context->trial; t; t = t->outer) {
    for (int i = 0; i < t->count; i++) {
      const TrialCell *input = &t->inputs[i];
      if (*rows <= input->row) {
        *rows = input->row + 1;
      }
      if (*columns <= input->column) {
        *columns = input->column + 1;
      }
    }
  }
  return true;
}

/* Whole rows and columns end with the longest content of any sheet, so that two
 * of them keep the same size. */
Area formula_clip(Context *context, Area area) {
  int32_t rows, columns;
  bool tall = area.bottom == FORMULA_ROWS - 1;
  bool wide = area.right == FORMULA_COLUMNS - 1;
  if ((tall || wide) && host_extent(context, &rows, &columns)) {
    if (tall) {
      area.bottom = area.top > rows - 1 ? area.top : rows - 1;
    }
    if (wide) {
      area.right = area.left > columns - 1 ? area.left : columns - 1;
    }
  }
  return area;
}

static bool same_cell(const TrialCell *item, int32_t sheet, int32_t row,
                      int32_t column) {
  return item->sheet == sheet && item->row == row && item->column == column;
}

static Value trial_element(Value value, int32_t row, int32_t column) {
  if (value.kind == FORMULA_MATRIX) {
    value = matrix_spread(value.as.matrix, row, column);
  }
  return value.kind == FORMULA_EMPTY ? value_number(0) : value;
}

static Value trial_cell(Context *context, int32_t sheet, int32_t row, int32_t column) {
  struct FormulaTrial *trial = context->trial;
  for (const struct FormulaTrial *t = trial; t; t = t->outer) {
    for (int i = 0; i < t->count; i++) {
      if (same_cell(&t->inputs[i], sheet, row, column)) {
        return t->inputs[i].value;
      }
    }
  }
  const FormulaHost *host = context->host;
  FormulaCellInfo info = {0};
  if (!host->describe) {
    return value_error(FORMULA_ERROR_UNSUPPORTED);
  }
  if (!host->describe(host->state, sheet, row, column, &info) || !info.formula) {
    return host->cell(host->state, sheet, row, column);
  }
  if (!info.tree) {
    return value_error(FORMULA_ERROR_UNSUPPORTED);
  }
  /* A shared array is calculated once at its origin, even when a follower
   * is requested first. Keep the entire matrix in the trial cache. */
  int32_t y = info.array ? info.array_row : 0;
  int32_t x = info.array ? info.array_column : 0;
  if (y < 0 || y > row || x < 0 || x > column) {
    return value_error(FORMULA_ERROR_REFERENCE);
  }
  row -= y;
  column -= x;
  unsigned hash =
      ((unsigned)sheet * 65537u + (unsigned)row * 257u + (unsigned)column) % 127;
  for (TrialCell *item = trial->buckets[hash]; item; item = item->next) {
    if (same_cell(item, sheet, row, column)) {
      return trial_element(item->value, y, x);
    }
  }
  if (context->depth >= NAME_DEPTH) {
    return value_error(FORMULA_ERROR_CALC);
  }
  TrialCell *item = formula_allocate(context->arena, sizeof *item);
  if (!item) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  *item = (TrialCell){trial->buckets[hash], sheet, row, column,
                      value_error(FORMULA_ERROR_CIRCULAR)};
  trial->buckets[hash] = item;
  Context inner = *context;
  inner.tree = info.tree;
  inner.sheet = sheet;
  inner.row = row;
  inner.column = column;
  inner.row_shift = info.row_shift - y;
  inner.column_shift = info.column_shift - x;
  inner.bindings = NULL;
  inner.array = info.array;
  inner.depth++;
  item->value = formula_calculate(&inner);
  return trial_element(item->value, y, x);
}

Value formula_multiple_operations(Call *call) {
  if (call->count != 3 && call->count != 5) {
    return value_error(FORMULA_ERROR_MISSING);
  }
  Context inner = *call->context;
  struct FormulaTrial *trial = formula_allocate(inner.arena, sizeof *trial);
  if (!trial) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  memset(trial, 0, sizeof *trial);
  trial->outer = inner.trial;
  const Area *target = NULL;
  for (int i = 0; i < call->count; i++) {
    Value v = call->args[i];
    if (v.kind != FORMULA_REFERENCE || v.as.areas->count != 1) {
      return value_error(FORMULA_ERROR_VALUE);
    }
    const Area *a = v.as.areas->areas;
    if (a->sheet != a->last_sheet || a->top != a->bottom || a->left != a->right) {
      return value_error(FORMULA_ERROR_VALUE);
    }
    if (!i) {
      target = a;
    } else {
      trial->inputs[trial->count++] =
          (TrialCell){NULL, a->sheet, a->top, a->left, call->args[i + 1]};
      i++; /* Skip the replacement value. */
    }
  }
  inner.trial = trial;
  return formula_cell(&inner, target->sheet, target->top, target->left);
}

Value formula_cell(Context *context, int32_t sheet, int32_t row, int32_t column) {
  Value value = context->trial
                    ? trial_cell(context, sheet, row, column)
                    : context->host->cell(context->host->state, sheet, row, column);
  formula_notice(context, &value);
  return value;
}

/* Merge the ordered stored cells with the (possibly absent) inputs. A
 * nested operation shadows outer inputs at the same position. Read every
 * stored formula through the trial so its ordinary result cannot leak in. */
typedef struct {
  Context *context;
  int32_t sheet;
  const Area *area;
  FormulaVisit visit;
  void *state;
  const TrialCell *next;
  bool stopped;
} TrialVisit;

static bool before(const TrialCell *cell, int32_t row, int32_t column) {
  return cell->row < row || (cell->row == row && cell->column < column);
}

static void advance_input(TrialVisit *v) {
  const TrialCell *last = v->next;
  v->next = NULL;
  for (const struct FormulaTrial *t = v->context->trial; t; t = t->outer) {
    for (int i = 0; i < t->count; i++) {
      const TrialCell *p = &t->inputs[i];
      if (p->sheet == v->sheet && p->row >= v->area->top && p->row <= v->area->bottom &&
          p->column >= v->area->left && p->column <= v->area->right &&
          (!last || before(last, p->row, p->column)) &&
          (!v->next || before(p, v->next->row, v->next->column))) {
        v->next = p;
      }
    }
  }
}

static bool visit_trial(void *state, int32_t row, int32_t column, const Value *stored) {
  TrialVisit *v = state;
  while (!v->stopped && v->next && before(v->next, row, column)) {
    const TrialCell *p = v->next;
    v->stopped = !v->visit(v->state, p->row, p->column, &p->value);
    advance_input(v);
  }
  if (!v->stopped && stored) {
    if (v->next && same_cell(v->next, v->sheet, row, column)) {
      advance_input(v);
    }
    Value value = formula_cell(v->context, v->sheet, row, column);
    v->stopped = !v->visit(v->state, row, column, &value);
  }
  return !v->stopped;
}

void formula_each(Context *context, int32_t sheet, const Area *area,
                  FormulaVisit visit, void *state) {
  const FormulaHost *host = context->host;
  if (!context->trial) {
    host->each(host->state, sheet, area, visit, state);
    return;
  }
  TrialVisit v = {context, sheet, area, visit, state, NULL, false};
  advance_input(&v);
  host->each(host->state, sheet, area, visit_trial, &v);
  visit_trial(&v, FORMULA_ROWS, 0, NULL);
}

void formula_notice(Context *context, const Value *value) {
  if (value->kind == FORMULA_ERROR && value->error == FORMULA_ERROR_UNSUPPORTED) {
    context->arena->unsupported = true;
  }
}

Matrix *formula_matrix(FormulaArena *arena, int32_t rows, int32_t columns) {
  if (rows < 1 || columns < 1 || rows > FORMULA_MATRIX_LIMIT / columns) {
    return NULL;
  }
  size_t header = (sizeof(Matrix) + 7) / 8 * 8;
  Matrix *matrix =
      formula_allocate(arena, header + (size_t)rows * (size_t)columns * sizeof(Value));
  if (matrix) {
    matrix->rows = rows;
    matrix->columns = columns;
    matrix->values = (Value *)((unsigned char *)matrix + header);
  }
  return matrix;
}

Value formula_area_matrix(Context *context, const Area *whole) {
  Area area = formula_clip(context, *whole);
  if (area.sheet != area.last_sheet) {
    return value_error(FORMULA_ERROR_VALUE);
  }
  Matrix *matrix = formula_matrix(context->arena, area.bottom - area.top + 1,
                                  area.right - area.left + 1);
  if (!matrix) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  Value *out = matrix->values;
  for (int32_t row = area.top; row <= area.bottom; row++) {
    for (int32_t column = area.left; column <= area.right; column++) {
      *out++ = formula_cell(context, area.sheet, row, column);
    }
  }
  return value_matrix(matrix);
}

Value formula_as_matrix(Context *context, Value value) {
  if (value.kind == FORMULA_MATRIX || value.kind == FORMULA_ERROR) {
    return value;
  }
  if (value.kind == FORMULA_REFERENCE) {
    return value.as.areas->count == 1
               ? formula_area_matrix(context, value.as.areas->areas)
               : value_error(FORMULA_ERROR_VALUE);
  }
  Matrix *matrix = formula_matrix(context->arena, 1, 1);
  if (matrix) {
    matrix->values[0] = value;
  }
  return value_matrix(matrix);
}

Value formula_scalar(Context *context, Value value) {
  if (value.kind == FORMULA_MATRIX) {
    return value.as.matrix->values[0];
  }
  if (value.kind != FORMULA_REFERENCE) {
    return value.kind == FORMULA_MISSING ? value_empty() : value;
  }
  const Areas *areas = value.as.areas;
  const Area *area = areas->areas;
  if (areas->count != 1 || area->sheet != area->last_sheet) {
    return value_error(FORMULA_ERROR_VALUE);
  }
  int32_t row = area->top, column = area->left;
  if (area->top != area->bottom) {
    if (area->left != area->right || context->row < area->top ||
        context->row > area->bottom) {
      return value_error(FORMULA_ERROR_VALUE);
    }
    row = context->row;
  } else if (area->left != area->right) {
    if (context->column < area->left || context->column > area->right) {
      return value_error(FORMULA_ERROR_VALUE);
    }
    column = context->column;
  }
  return formula_cell(context, area->sheet, row, column);
}

static Value areas_value(Context *context, int32_t count, Area **areas) {
  size_t header = (sizeof(Areas) + 7) / 8 * 8;
  Areas *list = formula_allocate(context->arena, header + (size_t)count * sizeof(Area));
  if (!list) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  list->count = count;
  list->areas = *areas = (Area *)((unsigned char *)list + header);
  Value value = value_empty();
  value.kind = FORMULA_REFERENCE;
  value.as.areas = list;
  return value;
}

Value formula_reference_area(Context *context, Area area) {
  Area *areas;
  Value value = areas_value(context, 1, &areas);
  if (!is_error(value)) {
    areas[0] = area;
  }
  return value;
}

/* A reference as the cell being calculated sees it. */
static int resolve(const Context *context, const FormulaReference *reference,
                   Area *area) {
  uint32_t flags = reference->flags;
  int32_t rows = context->row_shift, columns = context->column_shift;
  bool whole_rows = flags & FORMULA_WHOLE_ROWS;
  bool whole_columns = flags & FORMULA_WHOLE_COLUMNS;
  int32_t top =
      reference->row + (whole_columns || flags & FORMULA_FIXED_ROW ? 0 : rows);
  int32_t bottom = reference->last_row +
                   (whole_columns || flags & FORMULA_FIXED_LAST_ROW ? 0 : rows);
  int32_t left =
      reference->column + (whole_rows || flags & FORMULA_FIXED_COLUMN ? 0 : columns);
  int32_t right = reference->last_column +
                  (whole_rows || flags & FORMULA_FIXED_LAST_COLUMN ? 0 : columns);
  if (top < 0 || bottom < 0 || left < 0 || right < 0 || top >= FORMULA_ROWS ||
      bottom >= FORMULA_ROWS || left >= FORMULA_COLUMNS || right >= FORMULA_COLUMNS) {
    return FORMULA_ERROR_REFERENCE;
  }
  int32_t sheet = context->sheet, last = sheet;
  if (reference->sheet_length) {
    const FormulaHost *host = context->host;
    const char *strings = context->tree->strings;
    if (!host->find_sheet) {
      return FORMULA_ERROR_REFERENCE;
    }
    sheet = host->find_sheet(host->state, strings + reference->sheet,
                             reference->sheet_length);
    last = reference->last_sheet == reference->sheet
               ? sheet
               : host->find_sheet(host->state, strings + reference->last_sheet,
                                  reference->last_sheet_length);
    if (sheet < 0 || last < 0) {
      return FORMULA_ERROR_REFERENCE;
    }
  }
  *area = (Area){sheet < last ? sheet : last, sheet < last ? last : sheet,
                 top < bottom ? top : bottom, left < right ? left : right,
                 top < bottom ? bottom : top, left < right ? right : left};
  return FORMULA_ERROR_NONE;
}

/* ------------------------------------------------------------------ operators */

Value formula_check(Value value) {
  if (value.kind == FORMULA_NUMBER && !is_finite(value.as.number)) {
    return value_error(FORMULA_ERROR_NUMBER);
  }
  return value;
}

Value formula_power(double base, double exponent) {
  if (base == 0 && exponent <= 0) {
    return value_error(exponent < 0 ? FORMULA_ERROR_DIVIDE : FORMULA_ERROR_NUMBER);
  }
  return formula_check(value_number(pow(base, exponent)));
}

static bool is_wide(const Value *value) {
  if (value->kind == FORMULA_REFERENCE) {
    const Area *area = value->as.areas->areas;
    return value->as.areas->count != 1 || area->top != area->bottom ||
           area->left != area->right;
  }
  return value->kind == FORMULA_MATRIX;
}

static Value join(Context *context, Value left, Value right) {
  left = formula_to_text(context, left);
  right = formula_to_text(context, right);
  if (is_error(left) || is_error(right)) {
    return is_error(left) ? left : right;
  }
  size_t length = (size_t)left.length + right.length;
  if (length > FORMULA_RESULT_LIMIT) {
    return value_error(FORMULA_ERROR_VALUE);
  }
  char *text = formula_allocate(context->arena, length + 1);
  if (!text) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  memcpy(text, left.as.text, left.length);
  memcpy(text + left.length, right.as.text, right.length);
  text[length] = 0;
  return value_text(text, length);
}

static Value operate(Context *context, int mark, Value left, Value right) {
  if (is_error(left) || is_error(right)) {
    return is_error(left) ? left : right;
  }
  if (mark == '&') {
    return join(context, left, right);
  }
  if (mark == '+' || mark == '-' || mark == '*' || mark == '/' || mark == '^') {
    left = formula_to_number(context, left);
    right = formula_to_number(context, right);
    if (is_error(left) || is_error(right)) {
      return is_error(left) ? left : right;
    }
    double a = left.as.number, b = right.as.number;
    if (mark == '^') {
      return formula_power(a, b);
    }
    if (mark == '/' && b == 0) {
      return value_error(FORMULA_ERROR_DIVIDE);
    }
    return formula_check(value_number(mark == '+'   ? a + b
                                      : mark == '-' ? a - b
                                      : mark == '*' ? a * b
                                                    : a / b));
  }
  int order = formula_compare(&left, &right);
  return value_logical(mark == '='   ? order == 0
                       : mark == 'n' ? order != 0
                       : mark == '<' ? order < 0
                       : mark == 'l' ? order <= 0
                       : mark == '>' ? order > 0
                                     : order >= 0);
}

/* The two reference operators that combine areas, and the range between two. */
static Value combine(Context *context, int mark, Value left, Value right) {
  if (left.kind != FORMULA_REFERENCE || right.kind != FORMULA_REFERENCE) {
    return is_error(left)    ? left
           : is_error(right) ? right
                             : value_error(FORMULA_ERROR_VALUE);
  }
  const Areas *a = left.as.areas, *b = right.as.areas;
  Area *areas;
  if (mark == ':') {
    if (a->count != 1 || b->count != 1 || a->areas->sheet != b->areas->sheet) {
      return value_error(FORMULA_ERROR_VALUE);
    }
    const Area *p = a->areas, *q = b->areas;
    return formula_reference_area(
        context, (Area){p->sheet, p->last_sheet, p->top < q->top ? p->top : q->top,
                        p->left < q->left ? p->left : q->left,
                        p->bottom > q->bottom ? p->bottom : q->bottom,
                        p->right > q->right ? p->right : q->right});
  }
  int32_t room = mark == '~' ? a->count + b->count : a->count * b->count;
  Value value = areas_value(context, room, &areas);
  if (is_error(value)) {
    return value;
  }
  if (mark == '~') {
    memcpy(areas, a->areas, (size_t)a->count * sizeof *areas);
    memcpy(areas + a->count, b->areas, (size_t)b->count * sizeof *areas);
    return value;
  }
  int32_t found = 0;
  for (int32_t i = 0; i < a->count; i++) {
    for (int32_t j = 0; j < b->count; j++) {
      const Area *p = a->areas + i, *q = b->areas + j;
      Area shared = {p->sheet,
                     p->last_sheet,
                     p->top > q->top ? p->top : q->top,
                     p->left > q->left ? p->left : q->left,
                     p->bottom < q->bottom ? p->bottom : q->bottom,
                     p->right < q->right ? p->right : q->right};
      if (p->sheet == q->sheet && shared.top <= shared.bottom &&
          shared.left <= shared.right) {
        areas[found++] = shared;
      }
    }
  }
  ((Areas *)value.as.areas)->count = found;
  return found ? value : value_error(FORMULA_ERROR_NULL);
}

static Value binary(Context *context, int mark, Value left, Value right) {
  if (mark == ':' || mark == ' ' || mark == '~') {
    return combine(context, mark, left, right);
  }
  if (!context->array || !(is_wide(&left) || is_wide(&right))) {
    left = formula_scalar(context, left);
    return is_error(left)
               ? left
               : operate(context, mark, left, formula_scalar(context, right));
  }
  left = formula_as_matrix(context, left);
  right = formula_as_matrix(context, right);
  if (is_error(left) || is_error(right)) {
    return is_error(left) ? left : right;
  }
  const Matrix *a = left.as.matrix, *b = right.as.matrix;
  Matrix *result = formula_matrix(context->arena, a->rows > b->rows ? a->rows : b->rows,
                                  a->columns > b->columns ? a->columns : b->columns);
  if (!result) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  Value *out = result->values;
  for (int32_t row = 0; row < result->rows; row++) {
    for (int32_t column = 0; column < result->columns; column++) {
      *out++ = operate(context, mark, matrix_spread(a, row, column),
                       matrix_spread(b, row, column));
    }
  }
  return value_matrix(result);
}

/* Chains such as 1+2+3 hang from the left, thousands deep. They are calculated
 * from their first operand without going down one call per operator. */
static Value chain(Context *context, int32_t node) {
  const FormulaNode *nodes = context->tree->nodes;
  int32_t length = 0, first = node;
  while (first >= 0 && nodes[first].kind == NODE_BINARY) {
    length++;
    first = nodes[first].first;
  }
  int32_t *steps = formula_allocate(context->arena, (size_t)length * sizeof *steps);
  if (!steps) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  for (int32_t i = length, at = node; i > 0; at = nodes[at].first) {
    steps[--i] = at;
  }
  Value left = formula_evaluate(context, first);
  for (int32_t i = 0; i < length; i++) {
    const FormulaNode *step = &nodes[steps[i]];
    Value right = formula_evaluate(context, nodes[step->first].next);
    left = binary(context, step->mark, left, right);
  }
  return left;
}

static Value change_sign(Context *context, const FormulaNode *node, Value value) {
  if (is_error(value) || (node->kind == NODE_SIGN && node->mark == '+')) {
    /* A plus sign leaves its operand alone, OpenFormula 6.4.14. */
    return value;
  }
  value = formula_to_number(context, value);
  if (!is_error(value)) {
    value.as.number =
        node->kind == NODE_PERCENT ? value.as.number / 100 : -value.as.number;
  }
  return value;
}

static Value unary(Context *context, const FormulaNode *node) {
  Value value = formula_evaluate(context, node->first);
  if (!context->array || !is_wide(&value)) {
    return change_sign(context, node, formula_scalar(context, value));
  }
  value = formula_as_matrix(context, value);
  if (is_error(value)) {
    return value;
  }
  const Matrix *matrix = value.as.matrix;
  Matrix *result = formula_matrix(context->arena, matrix->rows, matrix->columns);
  if (!result) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  size_t count = (size_t)matrix->rows * (size_t)matrix->columns;
  for (size_t i = 0; i < count; i++) {
    result->values[i] = change_sign(context, node, matrix->values[i]);
  }
  return value_matrix(result);
}

/* ------------------------------------------------------------------ functions */

static bool single_kind(char kind) {
  return kind == 'n' || kind == 's' || kind == 'b' || kind == 'v' || kind == 'e';
}

static Value convert(Context *context, char kind, Value value) {
  switch (kind) {
  case 'n':
    return formula_to_number(context, value);
  case 's':
    return formula_to_text(context, value);
  case 'b':
    return formula_to_logical(value);
  default:
    return value;
  }
}

typedef struct {
  const char *signature;
  int fixed, required, group;
} Signature;

static Signature read_signature(const char *text) {
  Signature signature = {text, 0, -1, 0};
  const char *at = text;
  for (; *at && *at != '*'; at++) {
    if (*at == '|') {
      signature.required = signature.fixed;
    } else {
      signature.fixed++;
    }
  }
  if (signature.required < 0) {
    signature.required = signature.fixed;
  }
  if (*at == '*') {
    signature.group = (int)strlen(at + 1);
  }
  return signature;
}

/* The letter for an argument, or zero when there are too many. */
static char kind_at(const Signature *signature, int position) {
  int at = position;
  if (position < signature->fixed) {
    if (signature->required < signature->fixed && position >= signature->required) {
      at++;
    }
    return signature->signature[at];
  }
  if (!signature->group) {
    return 0;
  }
  size_t length = strlen(signature->signature);
  return signature
      ->signature[length - (size_t)signature->group +
                  (size_t)((position - signature->fixed) % signature->group)];
}

/* Runs a function once per element of its wide arguments. */
static Value run_spread(Context *context, Call *call, const char *kinds) {
  int32_t rows = 1, columns = 1;
  int count = call->count;
  Value *wide = call->args;
  for (int i = 0; i < count; i++) {
    if (single_kind(kinds[i]) && wide[i].kind == FORMULA_MATRIX) {
      const Matrix *matrix = wide[i].as.matrix;
      rows = matrix->rows > rows ? matrix->rows : rows;
      columns = matrix->columns > columns ? matrix->columns : columns;
    }
  }
  Matrix *result = formula_matrix(context->arena, rows, columns);
  Value *args = formula_allocate(context->arena, (size_t)count * sizeof *args);
  if (!result || !args) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  call->args = args;
  for (int32_t row = 0; row < rows; row++) {
    for (int32_t column = 0; column < columns; column++) {
      Value value = value_empty();
      for (int i = 0; i < count; i++) {
        args[i] = wide[i];
        if (single_kind(kinds[i]) && wide[i].kind == FORMULA_MATRIX) {
          args[i] =
              convert(context, kinds[i], matrix_spread(wide[i].as.matrix, row, column));
          if (kinds[i] != 'e' && is_error(args[i]) && !is_error(value)) {
            value = args[i];
          }
        }
      }
      if (!is_error(value)) {
        value = formula_scalar(context, formula_check(call->function->run(call)));
      }
      result->values[(size_t)row * (size_t)columns + (size_t)column] = value;
    }
  }
  return value_matrix(result);
}

static Value call_function(Context *context, const FormulaNode *node) {
  const FormulaFunction *function = node->function;
  if (!function) {
    return value_error(FORMULA_ERROR_NAME);
  }
  if (!function->run) {
    context->arena->unsupported = true;
    return value_error(FORMULA_ERROR_UNSUPPORTED);
  }
  Signature signature = read_signature(function->signature);
  int count = node->count;
  if (count < signature.required) {
    return value_error(FORMULA_ERROR_MISSING);
  }
  size_t slots = (size_t)(count ? count : 1);
  Value *args = formula_allocate(context->arena, slots * sizeof *args);
  int32_t *nodes = formula_allocate(context->arena, slots * sizeof *nodes);
  char *kinds = formula_allocate(context->arena, slots);
  if (!args || !nodes || !kinds) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  bool wide = false;
  int32_t item = node->first;
  for (int i = 0; i < count; i++, item = context->tree->nodes[item].next) {
    char kind = kind_at(&signature, i);
    if (!kind) {
      return value_error(FORMULA_ERROR_MISSING);
    }
    kinds[i] = kind;
    nodes[i] = item;
    Value value = value_empty();
    if (context->tree->nodes[item].kind == NODE_MISSING) {
      value.kind = FORMULA_MISSING;
      args[i] = i < signature.required && single_kind(kind)
                    ? convert(context, kind, value_empty())
                    : value;
      continue;
    }
    if (kind == 'l') {
      args[i] = value;
      continue;
    }
    if (kind == 'm' && !context->array) {
      Context wider = *context;
      wider.array = true;
      value = formula_evaluate(&wider, item);
    } else {
      value = formula_evaluate(context, item);
    }
    if (single_kind(kind)) {
      if (context->array && is_wide(&value)) {
        value = formula_as_matrix(context, value);
        wide = wide || !is_error(value);
      } else {
        value = formula_scalar(context, value);
        /* An empty cell for an optional argument is as good as none. */
        if (value.kind == FORMULA_EMPTY && i >= signature.required &&
            i < signature.fixed) {
          value.kind = FORMULA_MISSING;
        } else {
          value = convert(context, kind, value);
        }
      }
    }
    if (is_error(value) && kind != 'e' && kind != 'a') {
      return value;
    }
    args[i] = value;
  }
  Call call = {context, function, count, args, nodes};
  return wide ? run_spread(context, &call, kinds) : formula_check(function->run(&call));
}

/* ---------------------------------------------------------------------- nodes */

/* The formula behind a name, seen from the cell being calculated. */
static bool enter_name(const Context *context, const FormulaNode *node,
                       Context *inner) {
  const FormulaHost *host = context->host;
  const char *strings = context->tree->strings;
  if (!host->find_name || context->depth > NAME_DEPTH) {
    return false;
  }
  int32_t sheet = context->sheet;
  if (node->sheet >= 0) {
    const FormulaReference *reference = &context->tree->references[node->sheet];
    sheet = host->find_sheet ? host->find_sheet(host->state, strings + reference->sheet,
                                                reference->sheet_length)
                             : -1;
    if (sheet < 0) {
      return false;
    }
  }
  int32_t row = 0, column = 0, home = context->sheet;
  const FormulaTree *tree =
      host->find_name(host->state, sheet, strings + node->as.text.start,
                      node->as.text.length, &row, &column, &home);
  if (!tree) {
    return false;
  }
  *inner = *context;
  inner->bindings = NULL;
  inner->tree = tree;
  inner->sheet = home < 0 ? context->sheet : home;
  inner->row_shift = context->row - row;
  inner->column_shift = context->column - column;
  inner->depth++;
  return true;
}

static Value array_value(Context *context, const FormulaNode *node) {
  int32_t rows = node->as.rows;
  Matrix *matrix = formula_matrix(context->arena, rows, node->count / rows);
  if (!matrix) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  Value *out = matrix->values;
  for (int32_t item = node->first; item >= 0; item = context->tree->nodes[item].next) {
    *out++ = formula_evaluate(context, item);
  }
  return value_matrix(matrix);
}

Value formula_evaluate(Context *context, int32_t index) {
  const FormulaNode *node = &context->tree->nodes[index];
  switch (node->kind) {
  case NODE_NUMBER:
    return formula_check(value_number(node->as.number));
  case NODE_TEXT:
    return value_text(context->tree->strings + node->as.text.start,
                      node->as.text.length);
  case NODE_LOGICAL:
    return value_logical(node->logical);
  case NODE_ERROR: {
    Value error = value_error(node->error);
    formula_notice(context, &error);
    return error;
  }
  case NODE_ARRAY:
    return array_value(context, node);
  case NODE_REFERENCE: {
    Area area;
    int error = resolve(context, &context->tree->references[node->as.reference], &area);
    return error ? value_error(error) : formula_reference_area(context, area);
  }
  case NODE_NAME: {
    if (node->sheet < 0) {
      for (const Binding *b = context->bindings; b; b = b->previous) {
        if (!formula_compare_text(b->name, b->length,
                                  context->tree->strings + node->as.text.start,
                                  node->as.text.length)) {
          return b->value;
        }
      }
    }
    Context inner;
    return enter_name(context, node, &inner)
               ? formula_evaluate(&inner, inner.tree->root)
               : value_error(FORMULA_ERROR_NAME);
  }
  case NODE_CALL:
    return call_function(context, node);
  case NODE_SIGN:
  case NODE_PERCENT:
    return unary(context, node);
  case NODE_BINARY:
    return chain(context, index);
  default:
    return value_empty();
  }
}

Value formula_calculate(Context *context) {
  bool before = context->arena->unsupported;
  context->arena->unsupported = false;
  Value value = formula_evaluate(context, context->tree->root);
  if (!context->array) {
    value = formula_scalar(context, value);
  } else if (value.kind == FORMULA_REFERENCE) {
    value = formula_as_matrix(context, value);
  }
  bool unsupported = context->arena->unsupported;
  context->arena->unsupported = before;
  if (unsupported) {
    return value_error(FORMULA_ERROR_UNSUPPORTED);
  }
  return value.kind == FORMULA_EMPTY ? value_number(0) : value;
}

/* Areas in functions that read them later, such as INDIRECT, stay unknown. */
void formula_precedents(Context *context, FormulaAreaVisit visit, void *state) {
  const FormulaTree *tree = context->tree;
  for (int32_t i = 0; i < tree->node_count; i++) {
    const FormulaNode *node = &tree->nodes[i];
    if (node->kind == NODE_REFERENCE) {
      Area area;
      if (!resolve(context, &tree->references[node->as.reference], &area)) {
        visit(state, &area);
      }
    } else if (node->kind == NODE_NAME) {
      Context inner;
      if (enter_name(context, node, &inner)) {
        formula_precedents(&inner, visit, state);
      }
    }
  }
}

bool formula_only_areas(Context *context) {
  const FormulaTree *tree = context->tree;
  for (int32_t i = 0; i < tree->node_count; i++) {
    const FormulaNode *node = &tree->nodes[i];
    Context inner;
    bool good = node->kind == NODE_REFERENCE ||
                (node->kind == NODE_BINARY && node->mark == '~') ||
                (node->kind == NODE_NAME && enter_name(context, node, &inner) &&
                 formula_only_areas(&inner));
    if (!good) {
      return false;
    }
  }
  return tree->node_count > 0;
}

const char *formula_result_format(const FormulaTree *tree) {
  int32_t index = tree->root;
  for (int step = 0; index >= 0 && step < 8; step++) {
    const FormulaNode *node = &tree->nodes[index];
    if (node->kind != NODE_CALL || !node->function) {
      return "";
    }
    if (node->function->format) {
      return node->function->format;
    }
    /* A choice shows what it chose. */
    const char *name = node->function->name;
    if (strcmp(name, "IFERROR") == 0 || strcmp(name, "IFNA") == 0) {
      index = node->first;
    } else if (strcmp(name, "IF") == 0 && node->first >= 0) {
      index = tree->nodes[node->first].next;
    } else {
      return "";
    }
  }
  return "";
}
