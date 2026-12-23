#include "functions.h"

#include "../decimal_digits.h"

/* The gamma function, its logarithm and rounding on decimal digits. The
 * coefficients were calculated with fifty digits from the definitions in the NIST
 * Digital Library of Mathematical Functions, https://dlmf.nist.gov. */

static const double pi = 3.14159265358979323846;
static const double half_log_two_pi = 0.91893853320467274178;

/* 1/gamma(z) as a power series from z to the first power, DLMF 5.7.1. */
static const double reciprocal[] = {1,
                                    0.57721566490153286061,
                                    -0.65587807152025388108,
                                    -0.042002635034095235529,
                                    0.1665386113822914895,
                                    -0.042197734555544336748,
                                    -0.0096219715278769735621,
                                    0.0072189432466630995424,
                                    -0.0011651675918590651121,
                                    -0.00021524167411495097282,
                                    0.00012805028238811618615,
                                    -0.000020134854780788238656,
                                    -1.2504934821426706573e-6,
                                    1.1330272319816958824e-6,
                                    -2.0563384169776071035e-7,
                                    6.1160951044814158179e-9,
                                    5.0020076444692229301e-9,
                                    -1.1812745704870201446e-9,
                                    1.0434267116911005105e-10,
                                    7.782263439905071254e-12,
                                    -3.6968056186422057082e-12,
                                    5.100370287454475979e-13,
                                    -2.0583260535665067832e-14,
                                    -5.3481225394230179824e-15,
                                    1.2267786282382607902e-15};

enum { RECIPROCALS = sizeof reciprocal / sizeof *reciprocal };

/* The Stirling series, DLMF 5.11.1. */
static const double stirling[] = {0.083333333333333333333,   -0.0027777777777777777778,
                                  0.00079365079365079365079, -0.0005952380952380952381,
                                  0.00084175084175084175084, -0.0019175269175269175269,
                                  0.0064102564102564102564,  -0.02955065359477124183};

enum { STIRLINGS = sizeof stirling / sizeof *stirling };

double sin_pi(double x) {
  double rest = x - 2 * floor(x / 2);
  if (rest == 0 || rest == 1) {
    return 0;
  }
  if (rest == 0.5 || rest == 1.5) {
    return rest == 0.5 ? 1 : -1;
  }
  return sin(pi * (rest > 1 ? rest - 2 : rest));
}

double cos_pi(double x) {
  /* Taking whole turns off first keeps large numbers exact. */
  return sin_pi(fmod(fabs(x), 2) + 0.5);
}

static double stirling_rest(double x) {
  double square = 1 / (x * x), sum = 0;
  for (int i = STIRLINGS - 1; i >= 0; i--) {
    sum = sum * square + stirling[i];
  }
  return sum / x;
}

double gamma_function(double x) {
  if (x == floor(x)) {
    if (x <= 0) {
      return NAN;
    }
    if (x <= 171) {
      double product = 1;
      for (double factor = 2; factor < x; factor++) {
        product *= factor;
      }
      return product;
    }
  }
  if (x > 171.7) {
    return HUGE_VAL;
  }
  if (x < -20) {
    /* Reflection, DLMF 5.5.3. */
    return pi / (sin_pi(x) * gamma_function(1 - x));
  }
  if (x < 20) {
    /* Recurrence to a fraction between -1/2 and 1/2, DLMF 5.5.1. */
    double steps = floor(x + 0.5), z = x - steps, sum = 0;
    for (int i = RECIPROCALS - 1; i >= 0; i--) {
      sum = sum * z + reciprocal[i];
    }
    double product = 1 / (sum * z);
    for (double step = 0; step < steps; step++) {
      product *= z + step;
    }
    for (double step = -1; step >= steps; step--) {
      product /= z + step;
    }
    return product;
  }
  /* The power is split because it alone would overflow near the end. */
  double half = pow(x, x / 2 - 0.25);
  return half * exp(-x) * half * exp(half_log_two_pi + stirling_rest(x));
}

/* Near its zeros at 1 and 2 the logarithm keeps its digits through the series of
 * 1/gamma(1+z), which is one plus z times a rest. */
static double log_gamma_near(double x) {
  bool second = x > 1.5;
  double z = second ? x - 2 : x - 1, rest = 0;
  for (int i = RECIPROCALS - 1; i >= 1; i--) {
    rest = rest * z + reciprocal[i];
  }
  /* gamma(2+z) is (1+z) gamma(1+z). */
  return (second ? log1p(z) : 0) - log1p(z * rest);
}

double log_gamma(double x) {
  if (x <= 0 && x == floor(x)) {
    return NAN;
  }
  if (x < -20) {
    return log(pi / fabs(sin_pi(x))) - log_gamma(1 - x);
  }
  if (x < 20) {
    return x > 0.5 && x < 2.5 ? log_gamma_near(x) : log(fabs(gamma_function(x)));
  }
  return (x - 0.5) * log(x) - x + half_log_two_pi + stirling_rest(x);
}

double binomial(double n, double k) {
  double smaller = k < n - k ? k : n - k, result = 1;
  for (double step = 1; step <= smaller; step++) {
    /* Divides only where the running product is whole, so small results stay
     * exact. */
    result = result * (n - smaller + step) / step;
    if (!is_finite(result)) {
      break;
    }
  }
  return result < 9007199254740992.0 ? floor(result + 0.5) : result;
}

/* -------------------------------------------------------------------- rounding */

static double round_to(double value, double places, FormulaRounding rounding) {
  places = truncate(places);
  if (value == 0 || places > 330) {
    return value;
  }
  if (places < -330) {
    return 0;
  }
  FormulaDecimal decimal = formula_decimal(fabs(value));
  int count = decimal.count;
  formula_settle(&decimal);
  if (decimal.point + (int)places >= decimal.count) {
    /* Nothing to cut off, apart from the noise that settling removed. */
    if (decimal.count == count || decimal.point + (int)places > FORMULA_DIGITS) {
      return value;
    }
  }
  formula_round_places(&decimal, (int)places, rounding);
  double result = formula_decimal_value(&decimal);
  return value < 0 && result != 0 ? -result : result;
}

double round_half_up(double value, double places) {
  return round_to(value, places, FORMULA_HALF_UP);
}

double round_up(double value, double places) {
  return round_to(value, places, FORMULA_UP);
}

double round_down(double value, double places) {
  return round_to(value, places, FORMULA_DOWN);
}

double units_in(double value, double unit) {
  double units = value / unit;
  if (units == 0 || !is_finite(units)) {
    return units;
  }
  FormulaDecimal decimal = formula_decimal(fabs(units));
  formula_settle(&decimal);
  double result = formula_decimal_value(&decimal);
  return units < 0 ? -result : result;
}
