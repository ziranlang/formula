#include "functions.h"

/* Decisions, OpenFormula 6.15. Only the part that is chosen gets calculated. */

/* The value of an argument that is calculated on request. */
static Value part(Call *call, int index) {
  return index < call->count ? formula_evaluate(call->context, call->nodes[index])
                             : value_empty();
}

static Value scalar_part(Call *call, int index) {
  return formula_scalar(call->context, part(call, index));
}

static bool is_wide(const Value *value) {
  if (value->kind == FORMULA_REFERENCE) {
    const Area *area = value->as.areas->areas;
    return value->as.areas->count == 1 &&
           (area->top != area->bottom || area->left != area->right);
  }
  return value->kind == FORMULA_MATRIX;
}

/* IF takes text other than TRUE as false, where Excel gives #VALUE!. */
static Value condition(Value value) {
  Value logical = formula_to_logical(value);
  return value.kind == FORMULA_TEXT && is_error(logical) ? value_logical(false)
                                                         : logical;
}

/* What stands for a condition: the argument to take, or -1 for the logical. */
static int branch_of(const Call *call, bool holds) {
  int index = holds ? 1 : 2;
  return index < call->count ? index : -1;
}

/* In an array formula the condition decides for each of its elements. */
static Value choose_each(Call *call, const Matrix *tests) {
  Context *context = call->context;
  const Matrix *branches[3] = {NULL, NULL, NULL};
  int32_t rows = tests->rows, columns = tests->columns;
  for (int i = 1; i < 3 && i < call->count; i++) {
    Value value = formula_evaluate(context, call->nodes[i]);
    if (value.kind == FORMULA_ERROR) {
      Matrix *one = formula_matrix(context->arena, 1, 1);
      if (one) {
        one->values[0] = value;
      }
      value = value_matrix(one);
    } else {
      value = formula_as_matrix(context, value);
    }
    if (is_error(value)) {
      return value;
    }
    branches[i] = value.as.matrix;
    rows = branches[i]->rows > rows ? branches[i]->rows : rows;
    columns = branches[i]->columns > columns ? branches[i]->columns : columns;
  }
  Matrix *result = formula_matrix(context->arena, rows, columns);
  if (!result) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  Value *out = result->values;
  for (int32_t row = 0; row < rows; row++) {
    for (int32_t column = 0; column < columns; column++) {
      Value test = condition(matrix_spread(tests, row, column));
      if (!is_error(test)) {
        int branch = branch_of(call, test.as.logical);
        test = branch < 0 ? test : matrix_spread(branches[branch], row, column);
      }
      *out++ = test;
    }
  }
  return value_matrix(result);
}

static Value run_if(Call *call) {
  Value test = call->args[0];
  if (call->context->array && is_wide(&test)) {
    test = formula_as_matrix(call->context, test);
    return is_error(test) ? test : choose_each(call, test.as.matrix);
  }
  test = condition(formula_scalar(call->context, test));
  if (is_error(test)) {
    return test;
  }
  int branch = branch_of(call, test.as.logical);
  return branch < 0 ? test : part(call, branch);
}

/* The first argument, or the second in place of the errors asked for. */
static Value instead(Call *call, int only) {
  Context *context = call->context;
  Value value = part(call, 0);
  if (!(context->array && is_wide(&value))) {
    value = formula_scalar(context, value);
    if (!is_error(value) || (only && value.error != only)) {
      return value;
    }
    return part(call, 1);
  }
  value = formula_as_matrix(context, value);
  Value other = scalar_part(call, 1);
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
    const Value *item = &matrix->values[i];
    bool replace = item->kind == FORMULA_ERROR && (!only || item->error == only);
    result->values[i] = replace ? other : *item;
  }
  return value_matrix(result);
}

static Value run_iferror(Call *call) {
  return instead(call, 0);
}

static Value run_ifna(Call *call) {
  return instead(call, FORMULA_ERROR_MISSING);
}

static Value run_ifs(Call *call) {
  if (call->count % 2 != 0) {
    return bad_value();
  }
  for (int i = 0; i < call->count; i += 2) {
    Value test = formula_to_logical(scalar_part(call, i));
    if (is_error(test)) {
      return test;
    }
    if (test.as.logical) {
      return part(call, i + 1);
    }
  }
  return bad_value();
}

static Value run_switch(Call *call) {
  int i = 1;
  for (; i + 1 < call->count; i += 2) {
    Value value = scalar_part(call, i);
    if (is_error(value)) {
      return value;
    }
    if (formula_compare(&call->args[0], &value) == 0) {
      return part(call, i + 1);
    }
  }
  return i < call->count ? part(call, i) : value_error(FORMULA_ERROR_MISSING);
}

static Value run_choose(Call *call) {
  double position = floor(number_at(call, 0));
  return position >= 1 && position < call->count ? part(call, (int)position)
                                                 : bad_value();
}

/* How many logicals there are and how many hold. */
typedef struct {
  double count, holding;
  int error;
} Tally;

static bool tally_logical(void *state, const Value *value, bool direct) {
  Tally *tally = state;
  (void)direct;
  if (value->kind == FORMULA_ERROR) {
    tally->error = value->error;
    return false;
  }
  if (value->kind != FORMULA_TEXT) {
    tally->count++;
    tally->holding += formula_to_logical(*value).as.logical;
  }
  return true;
}

static Tally tally_of(Call *call) {
  Tally tally = {0, 0, 0};
  each_value(call, 0, call->count, tally_logical, &tally);
  for (int i = 0; i < call->count; i++) {
    /* An argument left out counts as false. Text does not count. */
    tally.count += call->args[i].kind == FORMULA_MISSING;
  }
  if (!tally.error && tally.count == 0) {
    tally.error = FORMULA_ERROR_VALUE;
  }
  return tally;
}

static Value run_and(Call *call) {
  Tally tally = tally_of(call);
  return tally.error ? value_error(tally.error)
                     : value_logical(tally.holding == tally.count);
}

static Value run_or(Call *call) {
  Tally tally = tally_of(call);
  return tally.error ? value_error(tally.error) : value_logical(tally.holding > 0);
}

static Value run_xor(Call *call) {
  Tally tally = tally_of(call);
  return tally.error ? value_error(tally.error)
                     : value_logical(fmod(tally.holding, 2) == 1);
}

static Value run_not(Call *call) {
  return value_logical(!call->args[0].as.logical);
}

static Value run_true(Call *call) {
  (void)call;
  return value_logical(true);
}

static Value run_false(Call *call) {
  (void)call;
  return value_logical(false);
}

/* Microsoft Excel LET. Each initializer sees the preceding bindings only. */
static Value run_let(Call *call) {
  if (call->count > 253 || !(call->count & 1)) {
    return bad_value();
  }
  Context local = *call->context;
  local.array = true;
  for (int i = 0; i < call->count - 1; i += 2) {
    const FormulaNode *node = &local.tree->nodes[call->nodes[i]];
    if (node->kind != NODE_NAME || node->sheet >= 0) {
      return bad_value();
    }
    const char *name = local.tree->strings + node->as.text.start;
    uint32_t length = node->as.text.length;
    if (length == 1 && (*name == 'c' || *name == 'C' || *name == 'r' || *name == 'R')) {
      return bad_value();
    }
    for (const Binding *b = local.bindings; b != call->context->bindings;
         b = b->previous) {
      if (!formula_compare_text(name, length, b->name, b->length)) {
        return bad_value();
      }
    }
    Binding *binding = formula_allocate(local.arena, sizeof *binding);
    if (!binding) {
      return value_error(FORMULA_ERROR_MEMORY);
    }
    binding->name = name;
    binding->length = length;
    binding->previous = local.bindings;
    binding->value = formula_evaluate(&local, call->nodes[i + 1]);
    local.bindings = binding;
  }
  return formula_evaluate(&local, call->nodes[call->count - 1]);
}

const FormulaFunction formula_logic_functions[] = {
    {"AND", "*r", run_and, NULL, false},
    {"CHOOSE", "nl*l", run_choose, NULL, false},
    {"FALSE", "", run_false, NULL, false},
    {"IF", "r|ll", run_if, NULL, false},
    {"IFERROR", "ll", run_iferror, NULL, false},
    {"IFNA", "ll", run_ifna, NULL, false},
    {"IFS", "ll*l", run_ifs, NULL, false},
    {"LET", "lll*l", run_let, NULL, false},
    {"NOT", "b", run_not, NULL, false},
    {"OR", "*r", run_or, NULL, false},
    {"SWITCH", "vll*l", run_switch, NULL, false},
    {"TRUE", "", run_true, NULL, false},
    {"XOR", "*r", run_xor, NULL, false},
    {NULL, NULL, NULL, NULL, false}};
