#include "functions.h"

#include "../../math/decimal.h"
#include <complex.h>
#include <float.h>

/* OpenFormula 1.3 part 4, COMPLEX and IM functions. Read decimal coefficients
 * directly so dates, percentages and other cell formats cannot match. */
static bool coefficient(const char *p, const char *end, bool unit, double *out) {
  bool negative = p < end && *p == '-';
  if (negative || (p < end && *p == '+')) {
    p++;
  }
  if (p == end && unit) {
    *out = negative ? -1 : 1;
    return true;
  }
  char digits[ZIRAN_DECIMAL_DIGITS + 1];
  size_t count = 0;
  int64_t exponent = 0;
  bool point = false, any = false;
  for (; p < end; p++) {
    if (*p == '.' && !point) {
      point = true;
      continue;
    }
    if (*p < '0' || *p > '9') {
      break;
    }
    any = true;
    exponent -= point;
    if (!count && *p == '0') {
      continue;
    }
    if (count < sizeof digits) {
      digits[count++] = *p;
    } else {
      exponent++;
      if (*p != '0') {
        digits[count - 1] = '1';
      }
    }
  }
  if (!any) {
    return false;
  }
  if (p < end && (*p == 'e' || *p == 'E')) {
    p++;
    bool down = p < end && *p == '-';
    if (down || (p < end && *p == '+')) {
      p++;
    }
    if (p == end) {
      return false;
    }
    int64_t power = 0;
    for (; p < end; p++) {
      if (*p < '0' || *p > '9') {
        return false;
      }
      if (power <= UINT32_MAX) {
        power = power * 10 + (*p - '0');
      }
    }
    exponent += down ? -power : power;
  }
  if (p != end) {
    return false;
  }
  double x = ziran_decimal(digits, count, exponent);
  *out = negative ? -x : x;
  return isfinite(x);
}

/* A real operand has no preferred suffix. Explicit units must agree. */
static int read_complex(Value v, double complex *z, char *suffix) {
  if (is_error(v)) {
    return v.error;
  }
  if (v.kind == FORMULA_NUMBER || v.kind == FORMULA_EMPTY) {
    *z = v.kind == FORMULA_NUMBER ? v.as.number : 0;
    return 0;
  }
  if (v.kind != FORMULA_TEXT) {
    return FORMULA_ERROR_VALUE;
  }
  if (!v.length) {
    return FORMULA_ERROR_NUMBER;
  }
  const char *start = v.as.text, *end = start + v.length;
  double x = 0, y = 0;
  if (end[-1] == 'i' || end[-1] == 'j') {
    end--;
    if (*suffix && *suffix != *end) {
      return FORMULA_ERROR_NUMBER;
    }
    *suffix = *end;
    for (const char *p = start; p < end; p++) {
      if (p != start && (*p == '+' || *p == '-') && p[-1] != 'e' && p[-1] != 'E') {
        if (!coefficient(start, p, false, &x)) {
          return FORMULA_ERROR_NUMBER;
        }
        start = p;
        break;
      }
    }
    if (!coefficient(start, end, true, &y)) {
      return FORMULA_ERROR_NUMBER;
    }
  } else if (!coefficient(start, end, false, &x)) {
    return FORMULA_ERROR_NUMBER;
  }
  *z = x + I * (y == 0 ? 0.0 : y);
  return 0;
}

static Value write_complex(Call *call, double complex z, char suffix) {
  double x = creal(z), y = cimag(z);
  if (!isfinite(x) || !isfinite(y)) {
    return bad_number();
  }
  char text[2 * FORMULA_NUMBER_TEXT + 2];
  int n = 0;
  if (x != 0 || y == 0) {
    n = formula_number_text(x, text);
  }
  if (y != 0) {
    if (y < 0) {
      text[n++] = '-';
    } else if (n) {
      text[n++] = '+';
    }
    if (fabs(y) != 1) {
      n += formula_number_text(fabs(y), text + n);
    }
    text[n++] = suffix ? suffix : 'i';
  }
  return formula_copy_text(call->context->arena, text, n);
}

static Value run_complex(Call *call) {
  char suffix = 'i';
  if (given(call, 2)) {
    Value s = call->args[2];
    if (s.length != 1 || (*s.as.text != 'i' && *s.as.text != 'j')) {
      return bad_value();
    }
    suffix = *s.as.text;
  }
  return write_complex(call, number_at(call, 0) + I * number_at(call, 1), suffix);
}

typedef struct {
  double complex result;
  char suffix;
  bool product;
  int error;
} Reduction;

static bool accumulate(void *state, const Value *v, bool direct) {
  (void)direct;
  Reduction *r = state;
  double complex z;
  r->error = read_complex(*v, &z, &r->suffix);
  if (r->error) {
    return false;
  }
  r->result = r->product ? r->result * z : r->result + z;
  return true;
}

static Value reduce_complex(Call *call) {
  bool product = strcmp(call->function->name, "IMPRODUCT") == 0;
  Reduction r = {product ? 1 : 0, 0, product, 0};
  each_value(call, 0, call->count, accumulate, &r);
  return r.error ? value_error(r.error) : write_complex(call, r.result, r.suffix);
}

/* Integer powers by squaring keep exact axis values (e.g. i^2) without
 * rounding small nonzero components of general powers to zero. */
static double complex power_of(double complex z, double complex w) {
  if (w == 0) {
    return 1;
  }
  if (z == 0) {
    return cimag(w) == 0 && creal(w) > 0 ? 0 : NAN;
  }
  if (w == 0.5) {
    return csqrt(z);
  }
  if (cimag(w) != 0 || trunc(creal(w)) != creal(w)) {
    return cpow(z, w);
  }
  double n = fabs(creal(w));
  if (creal(w) < 0) {
    z = 1 / z;
  }
  double complex result = 1;
  while (n >= 1) {
    if (fmod(n, 2)) {
      result *= z;
    }
    n = floor(n / 2);
    if (n >= 1) {
      z *= z;
    }
  }
  return result;
}

static Value binary_complex(Call *call) {
  char suffix = 0;
  double complex z, w;
  int error = read_complex(call->args[0], &z, &suffix);
  if (!error) {
    error = read_complex(call->args[1], &w, &suffix);
  }
  if (error) {
    return value_error(error);
  }
  const char *name = call->function->name;
  if (!strcmp(name, "IMPOWER")) {
    return write_complex(call, power_of(z, w), suffix);
  }
  if (!strcmp(name, "IMSUB")) {
    return write_complex(call, z - w, suffix);
  }
  return w == 0 ? bad_number() : write_complex(call, z / w, suffix);
}

static Value component(Call *call) {
  char suffix = 0;
  double complex z;
  int error = read_complex(call->args[0], &z, &suffix);
  if (error) {
    return value_error(error);
  }
  const char *name = call->function->name;
  if (!strcmp(name, "IMREAL")) {
    return value_number(creal(z));
  }
  if (!strcmp(name, "IMAGINARY")) {
    return value_number(cimag(z));
  }
  if (!strcmp(name, "IMARGUMENT")) {
    return z == 0 ? value_error(FORMULA_ERROR_DIVIDE) : value_number(carg(z));
  }
  double magnitude = cabs(z);
  return isfinite(magnitude) ? value_number(magnitude) : bad_number();
}

static bool gamma_pole(double complex z) {
  return cimag(z) == 0 && creal(z) <= 0 && trunc(creal(z)) == creal(z);
}

/* DLMF 5.5 and 5.11. Shift into the right half-plane for Stirling's
 * expansion. Reflection keeps the number of shifts bounded. */
static double complex complex_log_gamma(double complex z) {
  if (cimag(z) == 0 && creal(z) > 0) {
    return log_gamma(creal(z));
  }
  double pi = acos(-1.0);
  if (creal(z) < 0.5) {
    double complex w = pi * (fmod(creal(z), 2) + I * cimag(z));
    return log(pi) - clog(csin(w)) - complex_log_gamma(1 - z);
  }
  double complex shift = 0;
  while (creal(z) < 12) {
    shift += clog(z);
    z += 1;
  }
  double complex u = 1 / (z * z);
  double complex series = 1.0 / 1188 - u * (691.0 / 360360 - u / 156);
  series = 1.0 / 1260 - u * (1.0 / 1680 - u * series);
  series = 1.0 / 12 - u * (1.0 / 360 - u * series);
  return (z - 0.5) * clog(z) - z + 0.5 * log(2 * pi) + series / z - shift;
}

static double complex complete_gamma(double complex z) {
  if (gamma_pole(z)) {
    return NAN;
  }
  return cimag(z) == 0 ? gamma_function(creal(z)) : cexp(complex_log_gamma(z));
}

/* DLMF 8.9, upper incomplete gamma continued fraction, evaluated by
 * Lentz's method (DLMF 3.10). The exponential factor is applied later. */
static double complex upper_fraction(double complex a, double complex z) {
  double complex b = z + 1 - a, c = 1e300, d = 1 / b, h = d;
  for (int k = 1; k <= 10000; k++) {
    double complex q = k * (a - k);
    b += 2;
    d = b + q * d;
    c = b + q / c;
    d = 1 / (d == 0 ? 1e-300 : d);
    if (c == 0) {
      c = 1e-300;
    }
    double complex change = c * d;
    h *= change;
    if (cabs(change - 1) < 8 * DBL_EPSILON) {
      return h;
    }
  }
  return NAN;
}

/* DLMF 8.4.15, 8.8 and 6.6.2. At nonpositive integer shape only
 * the unregularized upper integral needs the exponential integral. */
static double complex pole_upper(double a, double complex z) {
  if (creal(z) >= 0 && cabs(z) >= 1) {
    return cexp(a * clog(z) - z) * upper_fraction(a, z);
  }
  double complex sum = -0.57721566490153286 - clog(z), term = 1;
  for (int k = 1; k <= 10000; k++) {
    term *= -z / k;
    sum -= term / k;
    if (cabs(term) <= DBL_EPSILON * cabs(sum)) {
      if (a < -10000) {
        return NAN;
      }
      double complex power = cexp(-z);
      for (int j = 1; j <= -a; j++) {
        power /= z;
        sum = (power - sum) / j;
      }
      return sum;
    }
  }
  return NAN;
}

/* DLMF 8.2 and 8.7. Compute the smaller tail directly for positive
 * real inputs. For left-half-plane arguments expand exp(-t) at zero. */
static double complex incomplete_gamma(double complex a, double complex z,
                                       bool lower, bool regularized) {
  if (z == 0) {
    if (creal(a) <= 0) {
      return NAN;
    }
    return lower ? 0 : regularized ? 1 : complete_gamma(a);
  }
  if (gamma_pole(a)) {
    if (regularized) {
      return lower ? 1 : 0;
    }
    return lower ? NAN : pole_upper(creal(a), z);
  }
  bool upper = creal(z) >= 0 && cabs(z) >= cabs(a) + 1;
  double complex exponent = a * clog(z);
  if (regularized) {
    exponent -= complex_log_gamma(a);
  }
  double complex tail;
  if (upper) {
    tail = cexp(exponent - z) * upper_fraction(a, z);
  } else {
    bool left = creal(z) < 0;
    double complex term = 1 / a, sum = term;
    for (int k = 1; ; k++) {
      term *= left ? (-z / k) * ((a + k - 1) / (a + k)) : z / (a + k);
      sum += term;
      if (cabs(term) <= DBL_EPSILON * cabs(sum)) {
        break;
      }
      if (k >= 10000) {
        return NAN;
      }
    }
    tail = cexp(left ? exponent : exponent - z) * sum;
  }
  if (upper == lower) {
    tail = (regularized ? 1 : complete_gamma(a)) - tail;
  }
  return tail;
}

static Value run_igamma(Call *call) {
  char suffix = 0;
  double complex a, z;
  int error = read_complex(call->args[0], &a, &suffix);
  if (!error) {
    error = read_complex(call->args[1], &z, &suffix);
  }
  if (error) {
    return value_error(error);
  }
  double complex result = incomplete_gamma(a, z, logical_or(call, 2, true),
                                          logical_or(call, 3, true));
  if (cimag(a) == 0 && cimag(z) == 0 &&
      (creal(z) >= 0 || (creal(a) > 0 && trunc(creal(a)) == creal(a)))) {
    result = creal(result);
  }
  if (call->function->name[1] == 'G') {
    if (!isfinite(creal(result)) || !isfinite(cimag(result))) {
      return bad_number();
    }
    return value_number(logical_or(call, 4, true) ? creal(result) : cimag(result));
  }
  return write_complex(call, result, suffix);
}

/* C99 7.3 principal branches. Reciprocal and inverse reciprocal functions
 * follow the definitions in DLMF 4.14, 4.23, 4.28 and 4.37. */
#define UNARY(name, expression)                                                        \
  static Value run_##name(Call *call) {                                                \
    char suffix = 0;                                                                   \
    double complex z;                                                                  \
    int error = read_complex(call->args[0], &z, &suffix);                              \
    if (error)                                                                         \
      return value_error(error);                                                       \
    return write_complex(call, (expression), suffix);                                  \
  }
UNARY(arccos, cacos(z))
UNARY(arccosh, cacosh(z))
UNARY(arccot, z == 0 ? acos(0.0) : catan(1 / z))
UNARY(arccoth, z == 0 ? NAN : catanh(1 / z))
UNARY(arccsc, z == 0 ? NAN : casin(1 / z))
UNARY(arccsch, z == 0 ? NAN : casinh(1 / z))
UNARY(arcsec, z == 0 ? NAN : cacos(1 / z))
UNARY(arcsech, z == 0 ? NAN : cacosh(1 / z))
UNARY(arcsin, casin(z))
UNARY(arcsinh, casinh(z))
UNARY(arctan, catan(z))
UNARY(arctanh, catanh(z))
UNARY(conjugate, conj(z))
UNARY(cos, ccos(z))
UNARY(cosh, ccosh(z))
UNARY(cot, z == 0 ? NAN : 1 / ctan(z))
UNARY(coth, z == 0 ? NAN : 1 / ctanh(z))
UNARY(csc, z == 0 ? NAN : 1 / csin(z))
UNARY(csch, z == 0 ? NAN : 1 / csinh(z))
UNARY(exp, cexp(z))
UNARY(fact, complete_gamma(z + 1))
UNARY(gamma, complete_gamma(z))
UNARY(inv, z == 0 ? NAN : 1 / z)
UNARY(ln, z == 0 ? NAN : clog(z))
UNARY(log10, z == 0 ? NAN : clog(z) / log(10.0))
UNARY(log2, z == 0 ? NAN : clog(z) / log(2.0))
UNARY(neg, -z)
UNARY(sec, 1 / ccos(z))
UNARY(sech, 1 / ccosh(z))
UNARY(sin, csin(z))
UNARY(sinh, csinh(z))
UNARY(sqrt, csqrt(z))
UNARY(tan, ctan(z))
UNARY(tanh, ctanh(z))
#undef UNARY

const FormulaFunction formula_complex_functions[] = {
    {"COMPLEX", "nn|s", run_complex, NULL, false},
    {"IMABS", "v", component, NULL, false},
    {"IMARCCOS", "v", run_arccos, NULL, false},
    {"IMARCCOSH", "v", run_arccosh, NULL, false},
    {"IMARCCOT", "v", run_arccot, NULL, false},
    {"IMARCCOTH", "v", run_arccoth, NULL, false},
    {"IMARCCSC", "v", run_arccsc, NULL, false},
    {"IMARCCSCH", "v", run_arccsch, NULL, false},
    {"IMARCSEC", "v", run_arcsec, NULL, false},
    {"IMARCSECH", "v", run_arcsech, NULL, false},
    {"IMARCSIN", "v", run_arcsin, NULL, false},
    {"IMARCSINH", "v", run_arcsinh, NULL, false},
    {"IMARCTAN", "v", run_arctan, NULL, false},
    {"IMARCTANH", "v", run_arctanh, NULL, false},
    {"IMARGUMENT", "v", component, NULL, false},
    {"IMCONJUGATE", "v", run_conjugate, NULL, false},
    {"IMCOS", "v", run_cos, NULL, false},
    {"IMCOSH", "v", run_cosh, NULL, false},
    {"IMCOT", "v", run_cot, NULL, false},
    {"IMCOTH", "v", run_coth, NULL, false},
    {"IMCSC", "v", run_csc, NULL, false},
    {"IMCSCH", "v", run_csch, NULL, false},
    {"IMDIV", "vv", binary_complex, NULL, false},
    {"IMEXP", "v", run_exp, NULL, false},
    {"IMFACT", "v", run_fact, NULL, false},
    {"IMGAMMA", "v", run_gamma, NULL, false},
    {"IGAMMA", "nn|bbb", run_igamma, NULL, false},
    {"IMIGAMMA", "vv|bb", run_igamma, NULL, false},
    {"IMAGINARY", "v", component, NULL, false},
    {"IMINV", "v", run_inv, NULL, false},
    {"IMLN", "v", run_ln, NULL, false},
    {"IMLOG10", "v", run_log10, NULL, false},
    {"IMLOG2", "v", run_log2, NULL, false},
    {"IMNEG", "v", run_neg, NULL, false},
    {"IMPOWER", "vv", binary_complex, NULL, false},
    {"IMPRODUCT", "r*r", reduce_complex, NULL, false},
    {"IMREAL", "v", component, NULL, false},
    {"IMSEC", "v", run_sec, NULL, false},
    {"IMSECH", "v", run_sech, NULL, false},
    {"IMSIN", "v", run_sin, NULL, false},
    {"IMSINH", "v", run_sinh, NULL, false},
    {"IMSQRT", "v", run_sqrt, NULL, false},
    {"IMSUB", "vv", binary_complex, NULL, false},
    {"IMSUM", "r*r", reduce_complex, NULL, false},
    {"IMTAN", "v", run_tan, NULL, false},
    {"IMTANH", "v", run_tanh, NULL, false},
    {NULL, NULL, NULL, NULL, false}};
