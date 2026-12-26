#include "functions.h"

/* Arithmetic, rounding, trigonometry and counting, OpenFormula 6.16. */

static const double pi = 3.14159265358979323846;
/* The largest whole number whose neighbours are whole numbers too. */
#define WHOLE_LIMIT 9007199254740992.0

/* Functions of one number that need nothing but a formula for it. */
#define REAL(name, expression)                                                         \
  static Value name(Call *call) {                                                      \
    double x = number_at(call, 0);                                                     \
    return value_number(expression);                                                   \
  }

/* Reciprocals such as the cotangent have no value where the original is zero. */
static Value one_over(double value) {
  return value == 0 ? bad_number() : value_number(1 / value);
}

#define RECIPROCAL(name, expression)                                                   \
  static Value name(Call *call) {                                                      \
    double x = number_at(call, 0);                                                     \
    return one_over(expression);                                                       \
  }

REAL(run_abs, fabs(x))
REAL(run_sign, x > 0 ? 1 : x < 0 ? -1 : 0)
REAL(run_sqrt, sqrt(x))
REAL(run_sqrtpi, sqrt(x *pi))
REAL(run_exp, exp(x))
REAL(run_expm1, expm1(x))
REAL(run_ln, log(x))
REAL(run_ln1p, log1p(x))
REAL(run_log10, log10(x))
REAL(run_log2, log2(x))
REAL(run_sin, sin(x))
REAL(run_cos, cos(x))
REAL(run_tan, tan(x))
REAL(run_sinh, sinh(x))
REAL(run_cosh, cosh(x))
REAL(run_tanh, tanh(x))
REAL(run_asin, asin(x))
REAL(run_acos, acos(x))
REAL(run_atan, atan(x))
REAL(run_asinh, asinh(x))
REAL(run_acosh, acosh(x))
REAL(run_atanh, atanh(x))
REAL(run_sinpi, sin_pi(x))
REAL(run_cospi, cos_pi(x))
REAL(run_tanpi, sin_pi(x) / cos_pi(x))
REAL(run_cotpi, cos_pi(x) / sin_pi(x))
REAL(run_acot, x == 0 ? pi / 2 : atan(1 / x))
REAL(run_acoth, atanh(1 / x))
REAL(run_degrees, x * 180 / pi)
REAL(run_radians, x *pi / 180)
REAL(run_int, floor(x))
REAL(run_ceil, ceil(x))
REAL(run_fact, gamma_function(x + 1))
REAL(run_fisherinv, tanh(x))
RECIPROCAL(run_cot, tan(x))
RECIPROCAL(run_coth, tanh(x))
RECIPROCAL(run_csc, sin(x))
RECIPROCAL(run_csch, sinh(x))
RECIPROCAL(run_sec, cos(x))
RECIPROCAL(run_sech, cosh(x))

static Value run_pi(Call *call) {
  (void)call;
  return value_number(pi);
}

/* A third argument asks for that root as well, as Gnumeric has it. */
static Value run_power(Call *call) {
  double root = number_or(call, 2, 1);
  return root == 0 ? bad_number()
                   : formula_power(number_at(call, 0), number_at(call, 1) / root);
}

static Value run_log(Call *call) {
  double x = number_at(call, 0), base = number_or(call, 1, 10);
  if (!(x > 0 && base > 0 && base != 1)) {
    return bad_number();
  }
  return value_number(base == 10 ? log10(x) : base == 2 ? log2(x) : log(x) / log(base));
}

static Value run_ilog(Call *call) {
  double x = number_at(call, 0), base = number_or(call, 1, 10);
  if (!(x > 0 && base > 1)) {
    return bad_number();
  }
  double result = floor(log(x) / log(base));
  while (pow(base, result + 1) <= x) {
    result++;
  }
  while (pow(base, result) > x) {
    result--;
  }
  return value_number(result);
}

static Value run_atan2(Call *call) {
  double x = number_at(call, 0), y = number_at(call, 1);
  return x == 0 && y == 0 ? value_error(FORMULA_ERROR_DIVIDE)
                          : value_number(atan2(y, x));
}

/* --------------------------------------------------------------------- rounding */

static Value run_round(Call *call) {
  return value_number(round_half_up(number_at(call, 0), number_or(call, 1, 0)));
}

static Value run_roundup(Call *call) {
  return value_number(round_up(number_at(call, 0), number_or(call, 1, 0)));
}

static Value run_rounddown(Call *call) {
  return value_number(round_down(number_at(call, 0), number_or(call, 1, 0)));
}

static Value run_ceiling(Call *call) {
  double x = number_at(call, 0), unit = number_or(call, 1, x < 0 ? -1 : 1);
  if (x == 0 || unit == 0) {
    return value_number(0);
  }
  if (x > 0 && unit < 0) {
    return bad_number();
  }
  return value_number(ceil(units_in(x, unit)) * unit);
}

static Value run_floor(Call *call) {
  double x = number_at(call, 0), unit = number_or(call, 1, x < 0 ? -1 : 1);
  if (x == 0) {
    return value_number(0);
  }
  if (unit == 0) {
    return value_error(FORMULA_ERROR_DIVIDE);
  }
  if (x > 0 && unit < 0) {
    return bad_number();
  }
  return value_number(floor(units_in(x, unit)) * unit);
}

/* CEILING.MATH and FLOOR.MATH go away from or to zero below zero when asked. */
static Value run_ceiling_math(Call *call) {
  double x = number_at(call, 0), unit = fabs(number_or(call, 1, 1));
  bool away = number_or(call, 2, 0) != 0;
  if (unit == 0) {
    return value_number(0);
  }
  double units = units_in(x, unit);
  return value_number((x < 0 && away ? floor(units) : ceil(units)) * unit);
}

static Value run_floor_math(Call *call) {
  double x = number_at(call, 0), unit = fabs(number_or(call, 1, 1));
  bool to_zero = number_or(call, 2, 0) != 0;
  if (unit == 0) {
    return value_number(0);
  }
  double units = units_in(x, unit);
  return value_number((x < 0 && to_zero ? ceil(units) : floor(units)) * unit);
}

static Value run_ceiling_precise(Call *call) {
  double unit = fabs(number_or(call, 1, 1));
  return value_number(unit == 0 ? 0 : ceil(units_in(number_at(call, 0), unit)) * unit);
}

static Value run_floor_precise(Call *call) {
  double unit = fabs(number_or(call, 1, 1));
  return value_number(unit == 0 ? 0 : floor(units_in(number_at(call, 0), unit)) * unit);
}

static Value run_mround(Call *call) {
  double x = number_at(call, 0), unit = number_at(call, 1);
  if (unit == 0 || x == 0) {
    return value_number(0);
  }
  if ((x > 0) != (unit > 0)) {
    return bad_number();
  }
  return value_number(floor(units_in(x, unit) + 0.5) * unit);
}

static Value run_even(Call *call) {
  double x = number_at(call, 0), size = 2 * ceil(fabs(x) / 2);
  return value_number(x < 0 && size != 0 ? -size : size);
}

static Value run_odd(Call *call) {
  double x = number_at(call, 0), size = fabs(x) < 1 ? 1 : fabs(x);
  size = 2 * ceil((size - 1) / 2) + 1;
  return value_number(x < 0 ? -size : size);
}

/* -------------------------------------------------------------------- division */

static Value run_mod(Call *call) {
  double x = number_at(call, 0), divisor = number_at(call, 1);
  if (divisor == 0) {
    return value_error(FORMULA_ERROR_DIVIDE);
  }
  /* The rest has the sign of the divisor, OpenFormula 6.16.42. */
  double rest = fmod(x, divisor);
  if (rest != 0 && (rest < 0) != (divisor < 0)) {
    rest += divisor;
  }
  return value_number(rest == 0 ? 0 : rest);
}

static Value run_quotient(Call *call) {
  double x = number_at(call, 0), divisor = number_at(call, 1);
  return divisor == 0 ? value_error(FORMULA_ERROR_DIVIDE)
                      : value_number(truncate(units_in(x, divisor)) + 0.0);
}

/* Euclid's algorithm, Elements VII, proposition 2. */
static double greatest_divisor(double a, double b) {
  while (b != 0) {
    double rest = fmod(a, b);
    a = b;
    b = rest;
  }
  return a;
}

static Value run_gcd(Call *call) {
  Numbers numbers = numbers_from(call, 0, call->count, false);
  double result = 0;
  for (int32_t i = 0; i < numbers.count; i++) {
    if (!(numbers.items[i] >= 0 && numbers.items[i] <= WHOLE_LIMIT)) {
      return bad_number();
    }
    result = greatest_divisor(result, floor(numbers.items[i]));
  }
  if (numbers.error) {
    return value_error(numbers.error);
  }
  return result > 0 ? value_number(result) : bad_number();
}

static Value run_lcm(Call *call) {
  Numbers numbers = numbers_from(call, 0, call->count, false);
  double result = 1;
  if (numbers.error) {
    return value_error(numbers.error);
  }
  for (int32_t i = 0; i < numbers.count; i++) {
    double value = floor(numbers.items[i]);
    if (!(value > 0 && value <= WHOLE_LIMIT)) {
      return bad_number();
    }
    result = result / greatest_divisor(result, value) * value;
    if (result > WHOLE_LIMIT) {
      return bad_number();
    }
  }
  return numbers.count ? value_number(result) : bad_number();
}

/* -------------------------------------------------------------------- counting */

static Value run_factdouble(Call *call) {
  double whole = floor(number_at(call, 0)), result = 1;
  if (!(whole >= 0 && whole <= 300)) {
    return bad_number();
  }
  for (double factor = whole; factor > 1; factor -= 2) {
    result *= factor;
  }
  return value_number(result);
}

static Value run_combin(Call *call) {
  double total = floor(number_at(call, 0)), chosen = floor(number_at(call, 1));
  return chosen >= 0 && total >= chosen ? value_number(binomial(total, chosen))
                                        : bad_number();
}

static Value run_combina(Call *call) {
  double total = floor(number_at(call, 0)), chosen = floor(number_at(call, 1));
  return total > 0 && chosen >= 0 && total + chosen <= WHOLE_LIMIT
             ? value_number(binomial(total + chosen - 1, chosen))
             : bad_number();
}

static Value run_permut(Call *call) {
  double total = floor(number_at(call, 0)), chosen = floor(number_at(call, 1));
  double result = 1;
  if (!(chosen >= 0 && total >= chosen)) {
    return bad_number();
  }
  for (double step = 0; step < chosen && is_finite(result); step++) {
    result *= total - step;
  }
  return value_number(result);
}

static Value run_permutationa(Call *call) {
  double total = floor(number_at(call, 0)), chosen = floor(number_at(call, 1));
  return total >= 0 && chosen >= 0 ? value_number(pow(total, chosen)) : bad_number();
}

static Value run_multinomial(Call *call) {
  Numbers numbers = numbers_from(call, 0, call->count, false);
  double total = 0, result = 1;
  if (numbers.error) {
    return value_error(numbers.error);
  }
  for (int32_t i = 0; i < numbers.count && is_finite(result); i++) {
    double part = floor(numbers.items[i]);
    if (!(part >= 0)) {
      return bad_number();
    }
    total += part;
    if (total > WHOLE_LIMIT) {
      return bad_number();
    }
    result *= binomial(total, part);
  }
  return value_number(result);
}

/* ------------------------------------------------------------------------ sums */

static Value run_sum(Call *call) {
  Numbers numbers = numbers_from(call, 0, call->count, false);
  return numbers.error ? value_error(numbers.error)
                       : value_number(sum_of(numbers.items, numbers.count));
}

static Value run_suma(Call *call) {
  Numbers numbers = numbers_from(call, 0, call->count, true);
  return numbers.error ? value_error(numbers.error)
                       : value_number(sum_of(numbers.items, numbers.count));
}

static Value run_product(Call *call) {
  Numbers numbers = numbers_from(call, 0, call->count, false);
  double result = numbers.count > 0;
  for (int32_t i = 0; i < numbers.count; i++) {
    result *= numbers.items[i];
  }
  return numbers.error ? value_error(numbers.error) : value_number(result);
}

static Value run_sumsq(Call *call) {
  Numbers numbers = numbers_from(call, 0, call->count, false);
  for (int32_t i = 0; i < numbers.count; i++) {
    numbers.items[i] *= numbers.items[i];
  }
  return numbers.error ? value_error(numbers.error)
                       : value_number(sum_of(numbers.items, numbers.count));
}

/* A power of two brings the largest number near 1, so that no square overflows or gets
 * lost and nothing is rounded before the sum. */
static Value run_hypot(Call *call) {
  Numbers numbers = numbers_from(call, 0, call->count, false);
  double most = 0;
  int power = 0;
  if (numbers.error) {
    return value_error(numbers.error);
  }
  for (int32_t i = 0; i < numbers.count; i++) {
    most = fmax(most, fabs(numbers.items[i]));
  }
  frexp(most, &power);
  for (int32_t i = 0; i < numbers.count; i++) {
    double scaled = ldexp(numbers.items[i], -power);
    numbers.items[i] = scaled * scaled;
  }
  return value_number(ldexp(sqrt(sum_of(numbers.items, numbers.count)), power));
}

typedef enum { SQUARES_LESS, SQUARES_MORE, DISTANCES } PairTerm;

static Value pair_sum(Call *call, PairTerm term) {
  Numbers a, b;
  int error = number_pairs(call, 0, 1, FORMULA_ERROR_VALUE, &a, &b);
  if (error) {
    return value_error(error);
  }
  for (int32_t i = 0; i < a.count; i++) {
    double x = a.items[i], y = b.items[i];
    a.items[i] = term == SQUARES_LESS   ? x * x - y * y
                 : term == SQUARES_MORE ? x * x + y * y
                                        : (x - y) * (x - y);
  }
  return value_number(sum_of(a.items, a.count));
}

static Value run_sumx2my2(Call *call) {
  return pair_sum(call, SQUARES_LESS);
}

static Value run_sumx2py2(Call *call) {
  return pair_sum(call, SQUARES_MORE);
}

static Value run_sumxmy2(Call *call) {
  return pair_sum(call, DISTANCES);
}

static Value run_sumproduct(Call *call) {
  Matrix products = {0, 0, NULL};
  double *items = NULL;
  size_t count = 0;
  for (int i = 0; i < call->count; i++) {
    Value value = formula_as_matrix(call->context, call->args[i]);
    if (is_error(value)) {
      return value;
    }
    const Matrix *factor = value.as.matrix;
    if (i == 0) {
      products.rows = factor->rows;
      products.columns = factor->columns;
      count = (size_t)factor->rows * (size_t)factor->columns;
      items = formula_allocate(call->context->arena, count * sizeof *items);
      if (!items) {
        return value_error(FORMULA_ERROR_MEMORY);
      }
    } else if (factor->rows != products.rows || factor->columns != products.columns) {
      return bad_value();
    }
    for (size_t j = 0; j < count; j++) {
      const Value *item = &factor->values[j];
      if (item->kind == FORMULA_ERROR) {
        return *item;
      }
      /* Text and logicals count as zero. */
      double number = item->kind == FORMULA_NUMBER ? item->as.number : 0;
      items[j] = i == 0 ? number : items[j] * number;
    }
  }
  return value_number(sum_of(items, (int32_t)count));
}

typedef struct {
  double x, power, step, sum;
  int error;
} Series;

static bool add_term(void *state, const Value *value, bool direct) {
  Series *series = state;
  (void)direct;
  if (value->kind != FORMULA_NUMBER) {
    series->error = is_error(*value) ? value->error : FORMULA_ERROR_VALUE;
    return false;
  }
  double power = series->power == 0 ? 1 : pow(series->x, series->power);
  series->sum += value->as.number * power;
  series->power += series->step;
  return true;
}

static Value run_seriessum(Call *call) {
  Series series = {number_at(call, 0), number_at(call, 1), number_at(call, 2), 0, 0};
  each_value(call, 3, 4, add_term, &series);
  return series.error ? value_error(series.error) : value_number(series.sum);
}

/* ----------------------------------------------------------------------- random */

static double random_number(Call *call) {
  const FormulaHost *host = call->context->host;
  return host->random ? host->random(host->state) : NAN;
}

static Value run_rand(Call *call) {
  return value_number(random_number(call));
}

static Value run_randbetween(Call *call) {
  double low = ceil(number_at(call, 0)), high = floor(number_at(call, 1));
  return low <= high ? value_number(low + floor(random_number(call) * (high - low + 1)))
                     : bad_number();
}

const FormulaFunction formula_math_functions[] = {
    {"ABS", "n", run_abs, NULL, false},
    {"ACOS", "n", run_acos, NULL, false},
    {"ACOSH", "n", run_acosh, NULL, false},
    {"ACOT", "n", run_acot, NULL, false},
    {"ACOTH", "n", run_acoth, NULL, false},
    {"ASIN", "n", run_asin, NULL, false},
    {"ASINH", "n", run_asinh, NULL, false},
    {"ATAN", "n", run_atan, NULL, false},
    {"ATAN2", "nn", run_atan2, NULL, false},
    {"ATANH", "n", run_atanh, NULL, false},
    {"CEIL", "n", run_ceil, NULL, false},
    {"CEILING", "n|n", run_ceiling, NULL, false},
    {"CEILING.MATH", "n|nn", run_ceiling_math, NULL, false},
    {"CEILING.PRECISE", "n|n", run_ceiling_precise, NULL, false},
    {"COMBIN", "nn", run_combin, NULL, false},
    {"COMBINA", "nn", run_combina, NULL, false},
    {"COS", "n", run_cos, NULL, false},
    {"COSH", "n", run_cosh, NULL, false},
    {"COSPI", "n", run_cospi, NULL, false},
    {"COT", "n", run_cot, NULL, false},
    {"COTH", "n", run_coth, NULL, false},
    {"COTPI", "n", run_cotpi, NULL, false},
    {"CSC", "n", run_csc, NULL, false},
    {"CSCH", "n", run_csch, NULL, false},
    {"DEGREES", "n", run_degrees, NULL, false},
    {"EVEN", "n", run_even, NULL, false},
    {"EXP", "n", run_exp, NULL, false},
    {"EXPM1", "n", run_expm1, NULL, false},
    {"FACT", "n", run_fact, NULL, false},
    {"FACTDOUBLE", "n", run_factdouble, NULL, false},
    {"FISHER", "n", run_atanh, NULL, false},
    {"FISHERINV", "n", run_fisherinv, NULL, false},
    {"FLOOR", "n|n", run_floor, NULL, false},
    {"FLOOR.MATH", "n|nn", run_floor_math, NULL, false},
    {"FLOOR.PRECISE", "n|n", run_floor_precise, NULL, false},
    {"GCD", "*r", run_gcd, NULL, false},
    {"HYPOT", "*r", run_hypot, NULL, false},
    {"ILOG", "n|n", run_ilog, NULL, false},
    {"INT", "n", run_int, NULL, false},
    {"ISO.CEILING", "n|n", run_ceiling_precise, NULL, false},
    {"LCM", "*r", run_lcm, NULL, false},
    {"LN", "n", run_ln, NULL, false},
    {"LN1P", "n", run_ln1p, NULL, false},
    {"LOG", "n|n", run_log, NULL, false},
    {"LOG10", "n", run_log10, NULL, false},
    {"LOG2", "n", run_log2, NULL, false},
    {"MOD", "nn", run_mod, NULL, false},
    {"MROUND", "nn", run_mround, NULL, false},
    {"MULTINOMIAL", "*r", run_multinomial, NULL, false},
    {"ODD", "n", run_odd, NULL, false},
    {"ODF.SUMPRODUCT", "m*m", run_sumproduct, NULL, false},
    {"PERMUT", "nn", run_permut, NULL, false},
    {"PERMUTATIONA", "nn", run_permutationa, NULL, false},
    {"PI", "", run_pi, NULL, false},
    {"POWER", "nn|n", run_power, NULL, false},
    {"PRODUCT", "*r", run_product, NULL, false},
    {"QUOTIENT", "nn", run_quotient, NULL, false},
    {"RADIANS", "n", run_radians, NULL, false},
    {"RAND", "", run_rand, NULL, true},
    {"RANDBETWEEN", "nn", run_randbetween, NULL, true},
    {"ROUND", "n|n", run_round, NULL, false},
    {"ROUNDDOWN", "n|n", run_rounddown, NULL, false},
    {"ROUNDUP", "n|n", run_roundup, NULL, false},
    {"SEC", "n", run_sec, NULL, false},
    {"SECH", "n", run_sech, NULL, false},
    {"SERIESSUM", "nnnm", run_seriessum, NULL, false},
    {"SIGN", "n", run_sign, NULL, false},
    {"SIN", "n", run_sin, NULL, false},
    {"SINH", "n", run_sinh, NULL, false},
    {"SINPI", "n", run_sinpi, NULL, false},
    {"SQRT", "n", run_sqrt, NULL, false},
    {"SQRTPI", "n", run_sqrtpi, NULL, false},
    {"SUM", "*r", run_sum, NULL, false},
    {"SUMA", "*r", run_suma, NULL, false},
    {"SUMPRODUCT", "m*m", run_sumproduct, NULL, false},
    {"SUMSQ", "*r", run_sumsq, NULL, false},
    {"SUMX2MY2", "mm", run_sumx2my2, NULL, false},
    {"SUMX2PY2", "mm", run_sumx2py2, NULL, false},
    {"SUMXMY2", "mm", run_sumxmy2, NULL, false},
    {"TAN", "n", run_tan, NULL, false},
    {"TANH", "n", run_tanh, NULL, false},
    {"TANPI", "n", run_tanpi, NULL, false},
    {"TRUNC", "n|n", run_rounddown, NULL, false},
    {NULL, NULL, NULL, NULL, false}};
