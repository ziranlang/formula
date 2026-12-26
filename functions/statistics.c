#include "functions.h"

/* Describing samples, OpenFormula 6.18. */

typedef Value (*Measure)(const Numbers *numbers);

static Value divided(double value, double by) {
  return by == 0 ? value_error(FORMULA_ERROR_DIVIDE) : value_number(value / by);
}

static Value measure(Call *call, bool all, Measure run) {
  Numbers numbers = numbers_from(call, 0, call->count, all);
  return numbers.error ? value_error(numbers.error) : run(&numbers);
}

static double squares_of(const Numbers *numbers) {
  return squares_around(numbers->items, numbers->count,
                        mean_of(numbers->items, numbers->count));
}

static Value measure_average(const Numbers *numbers) {
  return divided(sum_of(numbers->items, numbers->count), numbers->count);
}

static Value measure_max(const Numbers *numbers) {
  double result = numbers->count ? numbers->items[0] : 0;
  for (int32_t i = 1; i < numbers->count; i++) {
    result = numbers->items[i] > result ? numbers->items[i] : result;
  }
  return value_number(result);
}

static Value measure_min(const Numbers *numbers) {
  double result = numbers->count ? numbers->items[0] : 0;
  for (int32_t i = 1; i < numbers->count; i++) {
    result = numbers->items[i] < result ? numbers->items[i] : result;
  }
  return value_number(result);
}

static Value measure_product(const Numbers *numbers) {
  double result = numbers->count > 0;
  for (int32_t i = 0; i < numbers->count; i++) {
    result *= numbers->items[i];
  }
  return value_number(result);
}

static Value measure_sum(const Numbers *numbers) {
  return value_number(sum_of(numbers->items, numbers->count));
}

static Value measure_var(const Numbers *numbers) {
  return numbers->count < 2 ? value_error(FORMULA_ERROR_DIVIDE)
                            : value_number(squares_of(numbers) / (numbers->count - 1));
}

static Value measure_varp(const Numbers *numbers) {
  return numbers->count < 1 ? value_error(FORMULA_ERROR_DIVIDE)
                            : value_number(squares_of(numbers) / numbers->count);
}

static Value root(Value value) {
  return is_error(value) ? value : value_number(sqrt(value.as.number));
}

static Value measure_stdev(const Numbers *numbers) {
  return root(measure_var(numbers));
}

static Value measure_stdevp(const Numbers *numbers) {
  return root(measure_varp(numbers));
}

static Value measure_devsq(const Numbers *numbers) {
  return value_number(numbers->count ? squares_of(numbers) : 0);
}

static Value measure_avedev(const Numbers *numbers) {
  if (!numbers->count) {
    return bad_number();
  }
  double mean = mean_of(numbers->items, numbers->count), sum = 0;
  for (int32_t i = 0; i < numbers->count; i++) {
    sum += fabs(numbers->items[i] - mean);
  }
  return value_number(sum / numbers->count);
}

/* The sum of a power of the distances from the mean, in units of DEVIATION. */
static double moment_sum(const Numbers *numbers, int power, double deviation) {
  double mean = mean_of(numbers->items, numbers->count), sum = 0;
  for (int32_t i = 0; i < numbers->count; i++) {
    double unit = (numbers->items[i] - mean) / deviation;
    sum += power == 3 ? unit * unit * unit : unit * unit * unit * unit;
  }
  return sum;
}

static Value measure_skew(const Numbers *numbers) {
  double n = numbers->count;
  if (n < 3) {
    return value_error(FORMULA_ERROR_DIVIDE);
  }
  double deviation = sqrt(squares_of(numbers) / (n - 1));
  if (deviation == 0) {
    return value_error(FORMULA_ERROR_DIVIDE);
  }
  return value_number(moment_sum(numbers, 3, deviation) * n / ((n - 1) * (n - 2)));
}

static Value measure_skewp(const Numbers *numbers) {
  double n = numbers->count;
  if (n < 1) {
    return value_error(FORMULA_ERROR_DIVIDE);
  }
  double deviation = sqrt(squares_of(numbers) / n);
  return deviation == 0 ? value_error(FORMULA_ERROR_DIVIDE)
                        : value_number(moment_sum(numbers, 3, deviation) / n);
}

static Value measure_kurt(const Numbers *numbers) {
  double n = numbers->count;
  if (n < 4) {
    return value_error(FORMULA_ERROR_DIVIDE);
  }
  double deviation = sqrt(squares_of(numbers) / (n - 1));
  if (deviation == 0) {
    return value_error(FORMULA_ERROR_DIVIDE);
  }
  return value_number(moment_sum(numbers, 4, deviation) * n * (n + 1) /
                          ((n - 1) * (n - 2) * (n - 3)) -
                      3 * (n - 1) * (n - 1) / ((n - 2) * (n - 3)));
}

static Value measure_kurtp(const Numbers *numbers) {
  double n = numbers->count;
  if (n < 1) {
    return value_error(FORMULA_ERROR_DIVIDE);
  }
  double deviation = sqrt(squares_of(numbers) / n);
  return deviation == 0 ? value_error(FORMULA_ERROR_DIVIDE)
                        : value_number(moment_sum(numbers, 4, deviation) / n - 3);
}

static Value measure_median(const Numbers *numbers) {
  int32_t n = numbers->count;
  if (!n) {
    return bad_number();
  }
  sort_numbers(numbers->items, n);
  double upper = numbers->items[n / 2];
  return value_number(n % 2 ? upper : (numbers->items[n / 2 - 1] + upper) / 2);
}

static Value measure_geomean(const Numbers *numbers) {
  double sum = 0;
  for (int32_t i = 0; i < numbers->count; i++) {
    if (numbers->items[i] < 0) {
      return bad_number();
    }
    if (numbers->items[i] == 0) {
      return value_number(0);
    }
    sum += log(numbers->items[i]);
  }
  return numbers->count ? value_number(exp(sum / numbers->count)) : bad_number();
}

static Value measure_harmean(const Numbers *numbers) {
  double sum = 0;
  for (int32_t i = 0; i < numbers->count; i++) {
    if (numbers->items[i] <= 0) {
      return bad_number();
    }
    sum += 1 / numbers->items[i];
  }
  return numbers->count ? value_number(numbers->count / sum) : bad_number();
}

#define MEASURE(name, all, run)                                                        \
  static Value name(Call *call) {                                                      \
    return measure(call, all, run);                                                    \
  }

MEASURE(run_average, false, measure_average)
MEASURE(run_averagea, true, measure_average)
MEASURE(run_max, false, measure_max)
MEASURE(run_maxa, true, measure_max)
MEASURE(run_min, false, measure_min)
MEASURE(run_mina, true, measure_min)
MEASURE(run_var, false, measure_var)
MEASURE(run_varp, false, measure_varp)
MEASURE(run_vara, true, measure_var)
MEASURE(run_varpa, true, measure_varp)
MEASURE(run_stdev, false, measure_stdev)
MEASURE(run_stdevp, false, measure_stdevp)
MEASURE(run_stdeva, true, measure_stdev)
MEASURE(run_stdevpa, true, measure_stdevp)
MEASURE(run_devsq, false, measure_devsq)
MEASURE(run_avedev, false, measure_avedev)
MEASURE(run_skew, false, measure_skew)
MEASURE(run_skewp, false, measure_skewp)
MEASURE(run_kurt, false, measure_kurt)
MEASURE(run_kurtp, false, measure_kurtp)
MEASURE(run_median, false, measure_median)
MEASURE(run_geomean, false, measure_geomean)
MEASURE(run_harmean, false, measure_harmean)

/* How often each number comes, for the ones that come most often. */
static Value modes(Numbers numbers, bool several) {
  FormulaArena *arena = numbers.arena;
  if (numbers.error) {
    return value_error(numbers.error);
  }
  int32_t n = numbers.count;
  double *sorted = formula_allocate(arena, ((size_t)n + 1) * sizeof *sorted);
  double *found = formula_allocate(arena, ((size_t)n + 1) * sizeof *found);
  if (!sorted || !found) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  if (n) {
    memcpy(sorted, numbers.items, (size_t)n * sizeof *sorted);
  }
  sort_numbers(sorted, n);
  int32_t most = 1, count = 0;
  for (int32_t i = 0; i < n;) {
    int32_t end = i;
    while (end < n && sorted[end] == sorted[i]) {
      end++;
    }
    if (end - i > most) {
      most = end - i;
      count = 0;
    }
    if (end - i == most) {
      found[count++] = sorted[i];
    }
    i = end;
  }
  if (most < 2) {
    return value_error(FORMULA_ERROR_MISSING);
  }
  if (several) {
    Matrix *matrix = formula_matrix(arena, count, 1);
    for (int32_t i = 0; matrix && i < count; i++) {
      matrix->values[i] = value_number(found[i]);
    }
    return value_matrix(matrix);
  }
  /* The one that comes first in the sample. */
  for (int32_t i = 0; i < n; i++) {
    for (int32_t j = 0; j < count; j++) {
      if (numbers.items[i] == found[j]) {
        return value_number(found[j]);
      }
    }
  }
  return value_error(FORMULA_ERROR_MISSING);
}

static Value run_mode(Call *call) {
  return modes(numbers_from(call, 0, call->count, false), false);
}

static Value run_mode_mult(Call *call) {
  return modes(numbers_from(call, 0, call->count, false), true);
}

/* ------------------------------------------------------------------------- order */

/* The numbers of the first argument in ascending order. */
static int sorted_sample(Call *call, Numbers *numbers) {
  *numbers = numbers_from(call, 0, 1, false);
  if (!numbers->error && numbers->count == 0) {
    return FORMULA_ERROR_NUMBER;
  }
  if (!numbers->error) {
    sort_numbers(numbers->items, numbers->count);
  }
  return numbers->error;
}

static Value run_large(Call *call) {
  Numbers numbers;
  int error = sorted_sample(call, &numbers);
  double place = ceil(number_at(call, 1));
  if (error) {
    return value_error(error);
  }
  return place >= 1 && place <= numbers.count
             ? value_number(numbers.items[numbers.count - (int32_t)place])
             : bad_number();
}

static Value run_small(Call *call) {
  Numbers numbers;
  int error = sorted_sample(call, &numbers);
  double place = ceil(number_at(call, 1));
  if (error) {
    return value_error(error);
  }
  return place >= 1 && place <= numbers.count
             ? value_number(numbers.items[(int32_t)place - 1])
             : bad_number();
}

/* The value at a place between the sorted numbers, counted from zero. */
static Value between(const Numbers *numbers, double place) {
  double low = floor(place), part = place - low;
  if (!(place >= 0 && place <= numbers->count - 1)) {
    return bad_number();
  }
  double value = numbers->items[(int32_t)low];
  if (part > 0) {
    value += part * (numbers->items[(int32_t)low + 1] - value);
  }
  return value_number(value);
}

static Value quantile(Call *call, double part, bool exclusive) {
  Numbers numbers;
  int error = sorted_sample(call, &numbers);
  if (error) {
    return value_error(error);
  }
  if (!(part >= 0 && part <= 1)) {
    return bad_number();
  }
  return between(&numbers, exclusive ? part * (numbers.count + 1.0) - 1
                                     : part * (numbers.count - 1.0));
}

static Value run_percentile(Call *call) {
  return quantile(call, number_at(call, 1), false);
}

static Value run_percentile_exc(Call *call) {
  return quantile(call, number_at(call, 1), true);
}

static Value run_quartile(Call *call) {
  return quantile(call, truncate(number_at(call, 1)) / 4, false);
}

static Value run_quartile_exc(Call *call) {
  double quarter = truncate(number_at(call, 1));
  return quarter >= 1 && quarter <= 3 ? quantile(call, quarter / 4, true)
                                      : bad_number();
}

static Value percent_rank(Call *call, bool exclusive) {
  Numbers numbers;
  int error = sorted_sample(call, &numbers);
  double x = number_at(call, 1), digits = floor(number_or(call, 2, 3));
  if (error) {
    return value_error(error);
  }
  int32_t n = numbers.count, below = 0;
  if (digits < 1) {
    return bad_number();
  }
  if (x < numbers.items[0] || x > numbers.items[n - 1]) {
    return value_error(FORMULA_ERROR_MISSING);
  }
  while (below < n && numbers.items[below] < x) {
    below++;
  }
  double place = below;
  if (numbers.items[below] != x) {
    double low = numbers.items[below - 1], high = numbers.items[below];
    place = below - 1 + (x - low) / (high - low);
  }
  double rank = exclusive ? (place + 1) / (n + 1.0) : n == 1 ? 1 : place / (n - 1.0);
  return value_number(round_down(rank, digits));
}

static Value run_percentrank(Call *call) {
  return percent_rank(call, false);
}

static Value run_percentrank_exc(Call *call) {
  return percent_rank(call, true);
}

static Value rank(Call *call, bool average) {
  Numbers numbers = numbers_from(call, 1, 2, false);
  double x = number_at(call, 0), before = 0, equal = 0;
  bool ascending = number_or(call, 2, 0) != 0;
  if (numbers.error || (call->args[1].kind != FORMULA_REFERENCE &&
                        call->args[1].kind != FORMULA_MATRIX)) {
    return value_error(numbers.error ? numbers.error : FORMULA_ERROR_VALUE);
  }
  for (int32_t i = 0; i < numbers.count; i++) {
    before += ascending ? numbers.items[i] < x : numbers.items[i] > x;
    equal += numbers.items[i] == x;
  }
  return value_number(before + 1 + (average && equal > 1 ? (equal - 1) / 2 : 0));
}

static Value run_rank(Call *call) {
  return rank(call, false);
}

static Value run_rank_avg(Call *call) {
  return rank(call, true);
}

static Value run_trimmean(Call *call) {
  Numbers numbers;
  int error = sorted_sample(call, &numbers);
  double part = number_at(call, 1);
  if (error) {
    return value_error(error);
  }
  if (!(part >= 0 && part < 1)) {
    return bad_number();
  }
  int32_t cut = (int32_t)floor(units_in(numbers.count * part, 2));
  return value_number(mean_of(numbers.items + cut, numbers.count - 2 * cut));
}

static Value run_standardize(Call *call) {
  double deviation = number_at(call, 2);
  return deviation <= 0
             ? bad_number()
             : value_number((number_at(call, 0) - number_at(call, 1)) / deviation);
}

/* ---------------------------------------------------------------------- counting */

typedef struct {
  double numbers, values;
} Counts;

static bool count_value(void *state, const Value *value, bool direct) {
  Counts *counts = state;
  (void)direct;
  counts->numbers += value->kind == FORMULA_NUMBER;
  counts->values++;
  return true;
}

static Counts count_values(Call *call, int first) {
  Counts counts = {0, 0};
  each_value(call, first, call->count, count_value, &counts);
  return counts;
}

static Value run_count(Call *call) {
  return value_number(count_values(call, 0).numbers);
}

static Value run_counta(Call *call) {
  return value_number(count_values(call, 0).values);
}

static bool count_filled(void *state, const Value *value, bool direct) {
  (void)direct;
  *(double *)state += value->kind != FORMULA_TEXT || value->length > 0;
  return true;
}

/* Cells without content and with empty text. */
static Value run_countblank(Call *call) {
  double cells = 0, filled = 0;
  for (int i = 0; i < call->count; i++) {
    const Value *value = &call->args[i];
    if (value->kind == FORMULA_REFERENCE) {
      for (int32_t j = 0; j < value->as.areas->count; j++) {
        const Area *area = &value->as.areas->areas[j];
        cells += (area->bottom - area->top + 1.0) * (area->right - area->left + 1.0) *
                 (area->last_sheet - area->sheet + 1.0);
      }
    } else if (value->kind == FORMULA_MATRIX) {
      cells += (double)value->as.matrix->rows * value->as.matrix->columns;
    } else {
      cells++;
    }
  }
  each_value(call, 0, call->count, count_filled, &filled);
  return value_number(cells - filled);
}

/* The function of SUBTOTAL and AGGREGATE by its number. */
static Value total_of(int kind, const Numbers *numbers) {
  static const Measure measures[] = {measure_average, NULL,           NULL,
                                     measure_max,     measure_min,    measure_product,
                                     measure_stdev,   measure_stdevp, measure_sum,
                                     measure_var,     measure_varp};
  return kind == 2 ? value_number(numbers->count) : measures[kind - 1](numbers);
}

/* Excel AGGREGATE options (Microsoft Support). SUBTOTAL uses the same
 * reference scan with implicit options 0 or 1. */
static Value aggregate(Call *call, int kind, int options, int first) {
  const FormulaHost *host = call->context->host;
  Numbers numbers = {NULL, 0, 0, 0, call->context->arena, false};
  double filled = 0;
  int end = kind >= 14 ? 3 : call->count;
  if (kind >= 14 && (call->count != 4 || !given(call, 3))) {
    return bad_value();
  }
  for (int i = first; i < end; i++) {
    Value input = call->args[i];
    if (first == 1 && input.kind != FORMULA_REFERENCE) {
      return bad_value();
    }
    if (first == 2) {
      Context wide = *call->context;
      wide.array = true;
      input = formula_evaluate(&wide, call->nodes[i]);
      if (is_error(input) && (options & 2)) {
        continue;
      }
    }
    View view;
    int error = view_of(call->context, input, &view);
    if (error) {
      return value_error(error);
    }
    for (int32_t row = 0; row < view.rows; row++) {
      for (int32_t column = 0; column < view.columns; column++) {
        Value value = view_at(&view, row, column);
        FormulaCellInfo info;
        if (value.kind == FORMULA_EMPTY) {
          continue;
        }
        memset(&info, 0, sizeof info);
        if (!view.matrix && host->describe &&
            host->describe(host->state, view.area.sheet, view.area.top + row,
                           view.area.left + column, &info) &&
            ((options < 4 && info.subtotal) || ((options & 1) && info.hidden_row))) {
          continue;
        }
        if ((options & 2) && is_error(value)) {
          continue;
        }
        filled++;
        if (value.kind == FORMULA_ERROR && kind != 2 && kind != 3) {
          return value;
        }
        if (value.kind == FORMULA_NUMBER && !add_number(&numbers, value.as.number)) {
          return value_error(FORMULA_ERROR_MEMORY);
        }
      }
    }
  }
  if (kind <= 11) {
    return kind == 3 ? value_number(filled) : total_of(kind, &numbers);
  }
  if (kind == 12) {
    return measure_median(&numbers);
  }
  if (kind == 13) {
    return modes(numbers, false);
  }
  Value k = formula_to_number(
      call->context,
      formula_scalar(call->context, formula_evaluate(call->context, call->nodes[3])));
  if (is_error(k)) {
    return k;
  }
  if (!numbers.count) {
    return bad_number();
  }
  sort_numbers(numbers.items, numbers.count);
  double part = k.as.number;
  if (kind <= 15) {
    return between(&numbers, kind == 14 ? numbers.count - ceil(part) : ceil(part) - 1);
  }
  if (kind == 17 || kind == 19) {
    part = truncate(part) / 4;
  }
  if (!(part >= 0 && part <= 1)) {
    return bad_number();
  }
  return between(&numbers, kind >= 18 ? part * (numbers.count + 1.0) - 1
                                      : part * (numbers.count - 1.0));
}

static Value run_subtotal(Call *call) {
  double which = floor(number_at(call, 0));
  if (which >= 101 && which <= 111) {
    return aggregate(call, (int)which - 100, 1, 1);
  }
  return which >= 1 && which <= 11 ? aggregate(call, (int)which, 0, 1) : bad_number();
}

static Value run_aggregate(Call *call) {
  double kind = truncate(number_at(call, 0)), options = truncate(number_at(call, 1));
  if (!(kind >= 1 && kind <= 19 && options >= 0 && options <= 7)) {
    return bad_value();
  }
  return aggregate(call, (int)kind, (int)options, 2);
}

/* -------------------------------------------------------------- with conditions */

/* Up to this many ranges with a condition each. */
enum { CONDITIONS = 128 };

typedef struct {
  View views[CONDITIONS];
  Condition conditions[CONDITIONS];
  int count;
} Conditions;

/* Reads pairs of a range and its condition from argument FIRST on. */
static int read_conditions(Call *call, int first, Conditions *all) {
  all->count = 0;
  for (int i = first; i < call->count; i += 2) {
    if (i + 1 >= call->count || all->count == CONDITIONS) {
      return FORMULA_ERROR_VALUE;
    }
    View *view = &all->views[all->count];
    if (call->args[i].kind != FORMULA_REFERENCE &&
        call->args[i].kind != FORMULA_MATRIX) {
      return FORMULA_ERROR_VALUE;
    }
    int error = view_of(call->context, call->args[i], view);
    if (error) {
      return error;
    }
    if (view->rows != all->views[0].rows || view->columns != all->views[0].columns) {
      return FORMULA_ERROR_VALUE;
    }
    all->conditions[all->count++] = read_condition(call->context, call->args[i + 1]);
  }
  return FORMULA_ERROR_NONE;
}

static bool all_meet(const Conditions *all, int32_t row, int32_t column) {
  for (int i = 0; i < all->count; i++) {
    Value value = view_at(&all->views[i], row, column);
    if (!meets(&all->conditions[i], &value)) {
      return false;
    }
  }
  return true;
}

/* Goes to every place that meets all conditions, by row, until VISIT returns false. */
typedef struct {
  const Conditions *all;
  FormulaVisit visit;
  void *state;
  /* The range whose filled cells lead the way, or -1. */
  int leader;
} Matches;

static bool visit_match(void *state, int32_t row, int32_t column, const Value *value) {
  const Matches *matches = state;
  const Conditions *all = matches->all;
  const View *view = &all->views[matches->leader];
  row -= view->area.top;
  column -= view->area.left;
  return !meets(&all->conditions[matches->leader], value) ||
         !all_meet(all, row, column) ||
         matches->visit(matches->state, row, column, value);
}

static void each_match(Call *call, const Conditions *all, FormulaVisit visit,
                       void *state) {
  static const Value empty = {.kind = FORMULA_EMPTY};
  const FormulaHost *host = call->context->host;
  Matches matches = {all, visit, state, -1};
  const View *first = &all->views[0];
  for (int i = 0; host->each && i < all->count && matches.leader < 0; i++) {
    /* Empty cells can't meet this condition, so nothing has to look at them. */
    if (!all->views[i].matrix && !meets(&all->conditions[i], &empty)) {
      matches.leader = i;
    }
  }
  if (matches.leader >= 0) {
    Area area = all->views[matches.leader].area;
    area.bottom = area.top + first->rows - 1;
    area.right = area.left + first->columns - 1;
    formula_each(call->context, area.sheet, &area, visit_match, &matches);
    return;
  }
  for (int32_t row = 0; row < first->rows; row++) {
    for (int32_t column = 0; column < first->columns; column++) {
      if (all_meet(all, row, column) && !visit(state, row, column, &empty)) {
        return;
      }
    }
  }
}

typedef struct {
  View view;
  Numbers numbers;
  int error;
} Matching;

static bool add_match(void *state, int32_t row, int32_t column, const Value *ignored) {
  Matching *matching = state;
  Value value = view_at(&matching->view, row, column);
  (void)ignored;
  if (value.kind == FORMULA_ERROR) {
    matching->error = value.error;
  } else if (value.kind == FORMULA_NUMBER &&
             !add_number(&matching->numbers, value.as.number)) {
    matching->error = FORMULA_ERROR_MEMORY;
  }
  return !matching->error;
}

static bool count_match(void *state, int32_t row, int32_t column, const Value *value) {
  (void)row;
  (void)column;
  (void)value;
  ++*(double *)state;
  return true;
}

/* The numbers of a range at the places that meet every condition. */
static Value matching(Call *call, const Value *source, const Conditions *all,
                      Measure run) {
  Matching found;
  memset(&found, 0, sizeof found);
  found.numbers.arena = call->context->arena;
  found.error = view_of(call->context, *source, &found.view);
  if (!found.error) {
    each_match(call, all, add_match, &found);
  }
  if (!found.error && found.numbers.count == 0 && run != measure_sum) {
    found.error = FORMULA_ERROR_DIVIDE;
  }
  return found.error ? value_error(found.error) : run(&found.numbers);
}

static Conditions *new_conditions(Call *call) {
  return formula_allocate(call->context->arena, sizeof(Conditions));
}

static Value run_countifs(Call *call) {
  Conditions *all = new_conditions(call);
  double count = 0;
  int error = all ? read_conditions(call, 0, all) : FORMULA_ERROR_MEMORY;
  if (error) {
    return value_error(error);
  }
  each_match(call, all, count_match, &count);
  return value_number(count);
}

/* SUMIF and AVERAGEIF: a range, its condition and the numbers, which start at the
 * same place and take the size of the range, OpenFormula 6.16.62. */
static Value one_condition(Call *call, Measure run) {
  Conditions *all = new_conditions(call);
  Value source = given(call, 2) ? call->args[2] : call->args[0];
  Call pair = *call;
  pair.count = 2;
  int error = all ? read_conditions(&pair, 0, all) : FORMULA_ERROR_MEMORY;
  if (error) {
    return value_error(error);
  }
  const View *view = &all->views[0];
  if (source.kind == FORMULA_REFERENCE) {
    Area area = source.as.areas->areas[0];
    area.bottom = area.top + view->rows - 1;
    area.right = area.left + view->columns - 1;
    if (area.bottom >= FORMULA_ROWS || area.right >= FORMULA_COLUMNS) {
      return value_error(FORMULA_ERROR_REFERENCE);
    }
    source = formula_reference_area(call->context, area);
  } else if (source.kind != FORMULA_MATRIX || source.as.matrix->rows < view->rows ||
             source.as.matrix->columns < view->columns) {
    return bad_value();
  }
  return is_error(source) ? source : matching(call, &source, all, run);
}

static Value run_sumif(Call *call) {
  return one_condition(call, measure_sum);
}

static Value run_averageif(Call *call) {
  return one_condition(call, measure_average);
}

static Value many_conditions(Call *call, Measure run) {
  Conditions *all = new_conditions(call);
  View view;
  int error = all ? read_conditions(call, 1, all) : FORMULA_ERROR_MEMORY;
  error = error ? error : view_of(call->context, call->args[0], &view);
  if (error || view.rows != all->views[0].rows ||
      view.columns != all->views[0].columns) {
    return value_error(error ? error : FORMULA_ERROR_VALUE);
  }
  return matching(call, &call->args[0], all, run);
}

static Value run_sumifs(Call *call) {
  return many_conditions(call, measure_sum);
}

static Value run_averageifs(Call *call) {
  return many_conditions(call, measure_average);
}

static Value run_maxifs(Call *call) {
  return many_conditions(call, measure_max);
}

static Value run_minifs(Call *call) {
  return many_conditions(call, measure_min);
}

static Value run_percentof(Call *call) {
  Numbers part = numbers_from(call, 0, 1, false), all = numbers_from(call, 1, 2, false);
  if (part.error || all.error) {
    return value_error(part.error ? part.error : all.error);
  }
  return divided(sum_of(part.items, part.count), sum_of(all.items, all.count));
}

/* Normal density and distribution (OpenFormula NORMDIST). Near zero integrate
 * exp(-z²/2) by the positive series for erf (DLMF 7.6.2). In the tails use
 * Laplace's continued fraction for the Mills ratio (DLMF 7.9.1), so a small
 * lower tail is never obtained by subtracting two nearly equal numbers. */
static Value run_normdist(Call *call) {
  double x = number_at(call, 0), mean = number_at(call, 1), sd = number_at(call, 2);
  if (sd <= 0) {
    return bad_number();
  }
  double z = (x - mean) / sd;
  if (!isfinite(x - mean)) {
    z = x / sd - mean / sd;
  }
  double u = fabs(z), exponent = -0.5 * u * u;
  double density = 0.398942280401432678 * exp(exponent);
  if (!logical_or(call, 3, false)) {
    double result = density == 0 && sd < 1
                        ? exp(exponent - log(sd) - 0.918938533204672742)
                        : density / sd;
    return isfinite(result) ? value_number(result) : bad_number();
  }
  if (u < 2) {
    double term = z, sum = term;
    for (int k = 3; k <= 81; k += 2) {
      term *= z * z / k;
      sum += term;
      if (fabs(term) < 1e-17) {
        break;
      }
    }
    return value_number(0.5 + density * sum);
  }
  double fraction = 0;
  for (int k = 128; k > 0; k--) {
    fraction = k / (u + fraction);
  }
  double tail = density / (u + fraction);
  return value_number(z < 0 ? tail : 1 - tail);
}

/* Incomplete beta continued fraction, DLMF 8.17.22–23. Evaluate successive
 * convergents with the modified Lentz recurrence (DLMF 3.10). */
static double beta_fraction(double a, double b, double x) {
  double c = 1e200, d = 1, product = 1;
  for (int k = 1; k <= 1024; k++) {
    double m = k / 2, den = a + k - 1;
    double coefficient = k % 2 ? -(a + m) * (a + b + m) : m * (b - m);
    coefficient *= x / (den * (den + 1));
    c = 1 + coefficient / c;
    d = 1 + coefficient * d;
    if (fabs(c) < 1e-200) {
      c = 1e-200;
    }
    if (fabs(d) < 1e-200) {
      d = 1e-200;
    }
    d = 1 / d;
    double ratio = c * d;
    product *= ratio;
    if (!(k % 2) && fabs(ratio - 1) < 5e-16) {
      return product;
    }
  }
  return NAN;
}

/* Two-sided Student probability I_{v/(v+t²)}(v/2,1/2). Use the complementary
 * argument for small t. For large v expand the log gamma ratio directly
 * (Stirling series, DLMF 5.11) to avoid losing digits in the subtraction. */
static double student_probability(double t, double v) {
  if (t == 0) {
    return 1;
  }
  double a = v / 2, r = t * t / v;
  if (!isfinite(r)) {
    return 0;
  }
  double inv = 1 / a, square = inv * inv;
  double ratio =
      a < 16
          ? log_gamma(a + 0.5) - log_gamma(a)
          : 0.5 * log(a) +
                inv * (-1.0 / 8 +
                       square *
                           (1.0 / 192 +
                            square * (-1.0 / 640 + square * (17.0 / 14336 -
                                                             square * 31.0 / 18432))));
  double x = 1 / (1 + r), y = r / (1 + r);
  double factor = exp(ratio - 0.572364942924700087 - a * log1p(r)) * sqrt(y);
  return y < 1.5 / (a + 2.5) ? 1 - 2 * factor * beta_fraction(0.5, a, y)
                             : factor * beta_fraction(a, 0.5, x) / a;
}

/* Excel T.TEST and OpenFormula TTEST. Paired observations are filtered
 * together. Independent samples use pooled or Welch–Satterthwaite variance
 * (NIST/SEMATECH e-Handbook 1.3.5.3). */
static Value run_ttest(Call *call) {
  int tails = choice_or(call, 2, 0), type = choice_or(call, 3, 0);
  if (tails < 1 || tails > 2 || type < 1 || type > 3) {
    return bad_number();
  }
  Numbers a, b;
  if (type == 1) {
    int error = number_pairs(call, 0, 1, FORMULA_ERROR_MISSING, &a, &b);
    if (error) {
      return value_error(error);
    }
  } else {
    a = numbers_from(call, 0, 1, false);
    b = numbers_from(call, 1, 2, false);
    if (a.error || b.error) {
      return value_error(a.error ? a.error : b.error);
    }
  }
  double n = a.count, m = b.count;
  if (n < 2 || m < 2) {
    return value_error(FORMULA_ERROR_DIVIDE);
  }
  /* Common power-of-two scaling leaves t invariant and bounds the squares. */
  double largest = 0;
  for (int32_t i = 0; i < a.count; i++) {
    largest = fmax(largest, fabs(a.items[i]));
  }
  for (int32_t i = 0; i < b.count; i++) {
    largest = fmax(largest, fabs(b.items[i]));
  }
  int power = 0;
  frexp(largest, &power);
  for (int32_t i = 0; i < a.count; i++) {
    a.items[i] = ldexp(a.items[i], -power);
  }
  for (int32_t i = 0; i < b.count; i++) {
    b.items[i] = ldexp(b.items[i], -power);
  }
  double delta, variance, df;
  if (type == 1) {
    for (int32_t i = 0; i < a.count; i++) {
      a.items[i] -= b.items[i];
    }
    delta = mean_of(a.items, a.count);
    df = n - 1;
    variance = squares_of(&a) / (n * df);
  } else {
    delta = mean_of(a.items, a.count) - mean_of(b.items, b.count);
    double sa = squares_of(&a), sb = squares_of(&b);
    if (type == 2) {
      df = n + m - 2;
      variance = (sa + sb) / df * (1 / n + 1 / m);
    } else {
      double va = sa / (n * (n - 1)), vb = sb / (m * (m - 1));
      variance = va + vb;
      if (variance <= 0) {
        return value_error(FORMULA_ERROR_DIVIDE);
      }
      double p = va / variance, q = vb / variance;
      df = 1 / (p * p / (n - 1) + q * q / (m - 1));
    }
  }
  if (variance <= 0) {
    return value_error(FORMULA_ERROR_DIVIDE);
  }
  double probability = student_probability(delta / sqrt(variance), df);
  return isfinite(probability) ? value_number(probability * (tails / 2.0))
                               : bad_number();
}

/* ODF 1.3 Part 4, paired statistics and least-squares regression.
 * Scale the centered samples before products so even tiny or very large
 * observations can be correlated without squaring their units. */
typedef enum {
  CORRELATION,
  SQUARED,
  POPULATION,
  SAMPLE,
  SLOPE,
  INTERCEPT,
  PREDICTION,
  STANDARD_ERROR
} PairMeasure;

static double center_sample(Numbers *sample, double mean) {
  double scale = 0;
  for (int32_t i = 0; i < sample->count; i++) {
    sample->items[i] -= mean;
    scale = fmax(scale, fabs(sample->items[i]));
  }
  if (scale) {
    for (int32_t i = 0; i < sample->count; i++) {
      sample->items[i] /= scale;
    }
  }
  return scale;
}

static Value paired(Call *call, PairMeasure kind) {
  Numbers x, y;
  int base = kind == PREDICTION;
  int error = number_pairs(call, base + 1, base, FORMULA_ERROR_MISSING, &x, &y);
  if (error) {
    return value_error(error);
  }
  int32_t n = x.count;
  if (!n || (kind == SAMPLE && n < 2) || (kind == STANDARD_ERROR && n < 3)) {
    return value_error(FORMULA_ERROR_DIVIDE);
  }
  double mx = mean_of(x.items, n), my = mean_of(y.items, n);
  double sx = center_sample(&x, mx), sy = center_sample(&y, my);
  double xx = squares_around(x.items, n, 0), yy = squares_around(y.items, n, 0);
  double *products = formula_allocate(call->context->arena, (size_t)n * sizeof(double));
  if (!products) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  for (int32_t i = 0; i < n; i++) {
    products[i] = x.items[i] * y.items[i];
  }
  double xy = sum_of(products, n);
  if (kind == POPULATION || kind == SAMPLE) {
    return value_number(xy / (n - (kind == SAMPLE)) * sx * sy);
  }
  if (!xx) {
    return value_error(FORMULA_ERROR_DIVIDE);
  }
  if (kind == CORRELATION || kind == SQUARED) {
    if (!yy) {
      return value_error(FORMULA_ERROR_DIVIDE);
    }
    double r = xy / sqrt(xx * yy);
    r = fmax(-1, fmin(1, r));
    return value_number(kind == SQUARED ? r * r : r);
  }
  if (kind == STANDARD_ERROR) {
    for (int32_t i = 0; i < n; i++) {
      products[i] = y.items[i] - x.items[i] * (xy / xx);
    }
    return value_number(sy * sqrt(squares_around(products, n, 0) / (n - 2)));
  }
  double slope = xy / xx * sy / sx;
  if (kind == SLOPE) {
    return value_number(slope);
  }
  return value_number(my + ((base ? number_at(call, 0) : 0) - mx) * slope);
}

/* OpenFormula FREQUENCY. Count sorted data through each inclusive bound.
 * Repeated bounds have no new observations. */
static Value run_frequency(Call *call) {
  Numbers data = numbers_from(call, 0, 1, false),
          bins = numbers_from(call, 1, 2, false);
  if (data.error || bins.error) {
    return value_error(data.error ? data.error : bins.error);
  }
  Matrix *result = formula_matrix(call->context->arena, bins.count + 1, 1);
  if (!result) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  sort_numbers(data.items, data.count);
  sort_numbers(bins.items, bins.count);
  int32_t at = 0;
  for (int32_t i = 0; i < bins.count; i++) {
    int32_t start = at;
    while (at < data.count && data.items[at] <= bins.items[i]) {
      at++;
    }
    result->values[i] = value_number(at - start);
  }
  result->values[bins.count] = value_number(data.count - at);
  return value_matrix(result);
}

static Value run_correlation(Call *call) {
  return paired(call, CORRELATION);
}

static Value run_squared(Call *call) {
  return paired(call, SQUARED);
}

static Value run_population(Call *call) {
  return paired(call, POPULATION);
}

static Value run_sample(Call *call) {
  return paired(call, SAMPLE);
}

static Value run_slope(Call *call) {
  return paired(call, SLOPE);
}

static Value run_intercept(Call *call) {
  return paired(call, INTERCEPT);
}

static Value run_prediction(Call *call) {
  return paired(call, PREDICTION);
}

static Value run_standard_error(Call *call) {
  return paired(call, STANDARD_ERROR);
}

const FormulaFunction formula_statistics_functions[] = {
    {"CORREL", "rr", run_correlation, NULL, false},
    {"PEARSON", "rr", run_correlation, NULL, false},
    {"RSQ", "rr", run_squared, NULL, false},
    {"COVAR", "rr", run_population, NULL, false},
    {"COVARIANCE.P", "rr", run_population, NULL, false},
    {"COVARIANCE.S", "rr", run_sample, NULL, false},
    {"SLOPE", "rr", run_slope, NULL, false},
    {"INTERCEPT", "rr", run_intercept, NULL, false},
    {"FORECAST", "nrr", run_prediction, NULL, false},
    {"FORECAST.LINEAR", "nrr", run_prediction, NULL, false},
    {"STEYX", "rr", run_standard_error, NULL, false},
    {"FREQUENCY", "rr", run_frequency, NULL, false},
    {"AGGREGATE", "nnl*l", run_aggregate, NULL, false},
    {"AVEDEV", "*r", run_avedev, NULL, false},
    {"AVERAGE", "*r", run_average, NULL, false},
    {"AVERAGEA", "*r", run_averagea, NULL, false},
    {"AVERAGEIF", "rv|r", run_averageif, NULL, false},
    {"AVERAGEIFS", "rrv*rv", run_averageifs, NULL, false},
    {"COUNT", "*a", run_count, NULL, false},
    {"COUNTA", "*a", run_counta, NULL, false},
    {"COUNTBLANK", "r*r", run_countblank, NULL, false},
    {"COUNTIF", "rv", run_countifs, NULL, false},
    {"COUNTIFS", "rv*rv", run_countifs, NULL, false},
    {"DEVSQ", "*r", run_devsq, NULL, false},
    {"GEOMEAN", "*r", run_geomean, NULL, false},
    {"HARMEAN", "*r", run_harmean, NULL, false},
    {"KURT", "*r", run_kurt, NULL, false},
    {"KURTP", "*r", run_kurtp, NULL, false},
    {"LARGE", "rn", run_large, NULL, false},
    {"MAX", "*r", run_max, NULL, false},
    {"MAXA", "*r", run_maxa, NULL, false},
    {"MAXIFS", "rrv*rv", run_maxifs, NULL, false},
    {"MEDIAN", "*r", run_median, NULL, false},
    {"MIN", "*r", run_min, NULL, false},
    {"MINA", "*r", run_mina, NULL, false},
    {"MINIFS", "rrv*rv", run_minifs, NULL, false},
    {"MODE", "*r", run_mode, NULL, false},
    {"MODE.MULT", "*r", run_mode_mult, NULL, false},
    {"MODE.SNGL", "*r", run_mode, NULL, false},
    {"NORM.DIST", "nnnb", run_normdist, NULL, false},
    {"NORMDIST", "nnnb", run_normdist, NULL, false},
    {"PERCENTILE", "rn", run_percentile, NULL, false},
    {"PERCENTILE.EXC", "rn", run_percentile_exc, NULL, false},
    {"PERCENTILE.INC", "rn", run_percentile, NULL, false},
    {"PERCENTOF", "rr", run_percentof, "0.00%", false},
    {"PERCENTRANK", "rn|n", run_percentrank, NULL, false},
    {"PERCENTRANK.EXC", "rn|n", run_percentrank_exc, NULL, false},
    {"PERCENTRANK.INC", "rn|n", run_percentrank, NULL, false},
    {"QUARTILE", "rn", run_quartile, NULL, false},
    {"QUARTILE.EXC", "rn", run_quartile_exc, NULL, false},
    {"QUARTILE.INC", "rn", run_quartile, NULL, false},
    {"RANK", "nr|n", run_rank, NULL, false},
    {"RANK.AVG", "nr|n", run_rank_avg, NULL, false},
    {"RANK.EQ", "nr|n", run_rank, NULL, false},
    {"SKEW", "*r", run_skew, NULL, false},
    {"SKEW.P", "*r", run_skewp, NULL, false},
    {"SKEWP", "*r", run_skewp, NULL, false},
    {"SMALL", "rn", run_small, NULL, false},
    {"STANDARDIZE", "nnn", run_standardize, NULL, false},
    {"STDEV", "*r", run_stdev, NULL, false},
    {"STDEV.P", "*r", run_stdevp, NULL, false},
    {"STDEV.S", "*r", run_stdev, NULL, false},
    {"STDEVA", "*r", run_stdeva, NULL, false},
    {"STDEVP", "*r", run_stdevp, NULL, false},
    {"STDEVPA", "*r", run_stdevpa, NULL, false},
    {"SUBTOTAL", "nr*r", run_subtotal, NULL, false},
    {"SUMIF", "rv|r", run_sumif, NULL, false},
    {"SUMIFS", "rrv*rv", run_sumifs, NULL, false},
    {"TRIMMEAN", "rn", run_trimmean, NULL, false},
    {"T.TEST", "rrnn", run_ttest, NULL, false},
    {"TTEST", "rrnn", run_ttest, NULL, false},
    {"VAR", "*r", run_var, NULL, false},
    {"VAR.P", "*r", run_varp, NULL, false},
    {"VAR.S", "*r", run_var, NULL, false},
    {"VARA", "*r", run_vara, NULL, false},
    {"VARP", "*r", run_varp, NULL, false},
    {"VARPA", "*r", run_varpa, NULL, false},
    {NULL, NULL, NULL, NULL, false}};
