#include "functions.h"

#include "../../math/ziran_bessel.h"
#include <float.h>

/* DLMF 10.25.2. Sum I from its largest term outwards so that
 * neither an underflowing first term nor a large factorial loses the sum. */
static double modified_first_kind(double x, int n) {
  double half = x / 2;
  if (!half) {
    return n == 0;
  }
  if (x > 2 * n + 1500) {
    return INFINITY;
  }
  int peak = (int)((hypot(n, x) - n) / 2);
  double ratio = half * half;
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

/* OpenFormula 1.3 6.16.12–15. Truncate fractional orders as in Excel.
 * Bound the linear recurrence work before converting to an integer. */
static Value run_bessel(Call *call) {
  char kind = call->function->name[6];
  double x = number_at(call, 0), order = number_at(call, 1);
  if (!(order >= 0 && order < 1000001) || ((kind == 'K' || kind == 'Y') && x <= 0)) {
    return bad_number();
  }
  int n = (int)order;
  double result =
      kind == 'I' ? modified_first_kind(fabs(x), n) : ziran_bessel(fabs(x), n, kind);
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
