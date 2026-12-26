#include "functions.h"

#include <complex.h>
#include <float.h>

/* DLMF 10.2.2 and 10.25.2. Sum I from its largest term outwards so that
 * neither an underflowing first term nor a large factorial loses the sum. */
static double first_kind(double x, int n, bool modified) {
  double half = x / 2;
  if (!half) {
    return n == 0;
  }
  if (modified && x > 2 * n + 1500) {
    return INFINITY;
  }
  int peak = modified ? (int)((hypot(n, x) - n) / 2) : 0;
  double ratio = half * half * (modified ? 1 : -1);
  double sum = 1, term = 1;
  for (int k = peak; k > 0; k--) {
    term *= k * (n + (double)k) / ratio;
    sum += term;
    if (term <= DBL_EPSILON * sum) {
      break;
    }
  }
  term = 1;
  for (int k = peak + 1; k < peak + 100000; k++) {
    term *= ratio / (k * (n + (double)k));
    sum += term;
    if (fabs(term) <= DBL_EPSILON * fabs(sum)) {
      return exp((n + 2 * peak) * log(half) - log_gamma(peak + 1) -
                 log_gamma(n + peak + 1) + log(sum));
    }
  }
  return NAN;
}

/* DLMF 10.8.2 and 10.31.2. Differentiate the logarithmic series to
 * obtain order one alongside order zero (Y1 = -Y0', K1 = -K0'). */
static void small_pair(double x, char kind, double *a, double *b) {
  double u = x * x / 4 * (kind == 'K' ? 1 : -1);
  double term = 1, sum = 1, derivative = 0, harmonic = 0, h = 0, dh = 0;
  for (int k = 1; k <= 24; k++) {
    term *= u / (k * k);
    harmonic += 1.0 / k;
    sum += term;
    derivative += 2 * k * term;
    h += harmonic * term;
    dh += 2 * k * harmonic * term;
  }
  double scale = kind == 'K' ? -1 : 1 / acos(0.0);
  double l = log(x) - log(2.0) + 0.57721566490153286;
  *a = scale * (l * sum - h);
  *b = scale * (dh - sum - l * derivative) / x;
}

/* DLMF 10.32.8, 10.27.8. Substitute t = 1 + s^2/z in the integral
 * for K and rotate to z = -ix for J+iY. The even Gaussian integrands
 * admit a trapezoidal sum, with exp(-s^2) below 2e-28 past s = 8.
 * Leave the exponential out of K until after the order recurrence. */
static void large_pair(double x, char kind, double *a, double *b) {
  double complex inverse = (kind == 'K' ? 1 : I) / x;
  double complex zero = 0.5, one = 0;
  for (int k = 1; k <= 64; k++) {
    double t = k * k / 64.0;
    double complex root = csqrt(1 + t * inverse / 2);
    double weight = exp(-t);
    zero += weight / root;
    one += 2 * t * weight * root;
  }
  double scale = sqrt(2 / x) / 8;
  if (kind == 'K') {
    *a = scale * creal(zero);
    *b = scale * creal(one);
  } else {
    double complex phase = scale * (cos(x) + I * sin(x)) * (1 - I) /
                           (sqrt(2.0) * acos(0.0));
    *a = kind == 'J' ? creal(phase * zero) : cimag(phase * zero);
    *b = kind == 'J' ? cimag(phase * one) : -creal(phase * one);
  }
}

/* DLMF 10.6, 10.29, 10.74. Recur downwards for J above the turning
 * point in order, normalizing against the larger of J0 and J1. */
static double bessel(double x, int n, char kind) {
  if (kind == 'I' || (kind == 'J' && x < 2)) {
    return first_kind(x, n, kind == 'I');
  }
  double a, b;
  if (x < 2) {
    small_pair(x, kind, &a, &b);
  } else {
    large_pair(x, kind, &a, &b);
  }
  if (kind == 'J' && n > x) {
    double next = 0, current = 1, target = 0;
    for (int k = n + 32 + (int)(16 * cbrt(n)); k > 0; k--) {
      if (k == n) {
        target = current;
      }
      double previous = 2 * k / x * current - next;
      next = current;
      current = previous;
      if (fabs(current) > 1e150) {
        next *= 1e-150;
        current *= 1e-150;
        target *= 1e-150;
      }
    }
    return target * (fabs(a) > fabs(b) ? a / current : b / next);
  }
  double exponent = kind == 'K' && x >= 2 ? -x : 0;
  for (int k = 1; k < n; k++) {
    if (kind == 'K' && b > 1e150 && exponent < 0) {
      a *= 1e-150;
      b *= 1e-150;
      exponent += 150 * log(10.0);
    }
    double next = 2 * k / x * b + (kind == 'K' ? a : -a);
    a = b;
    b = next;
    if (!isfinite(b)) {
      return NAN;
    }
  }
  double result = n ? b : a;
  return exponent ? exp(log(result) + exponent) : result;
}

/* OpenFormula 1.3 6.16.12–15. Truncate fractional orders as in Excel.
 * Bound the linear recurrence work before converting to an integer. */
static Value run_bessel(Call *call) {
  char kind = call->function->name[6];
  double x = number_at(call, 0), order = number_at(call, 1);
  if (!(order >= 0 && order < 1000001) || ((kind == 'K' || kind == 'Y') && x <= 0)) {
    return bad_number();
  }
  int n = (int)order;
  double result = bessel(fabs(x), n, kind);
  if (x < 0 && n % 2) {
    result = -result;
  }
  return isfinite(result) ? value_number(result) : bad_number();
}

const FormulaFunction formula_bessel_functions[] = {
    {"BESSELI", "nn", run_bessel, NULL, false},
    {"BESSELJ", "nn", run_bessel, NULL, false},
    {"BESSELK", "nn", run_bessel, NULL, false},
    {"BESSELY", "nn", run_bessel, NULL, false},
    {NULL, NULL, NULL, NULL, false}};
