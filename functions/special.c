#include "functions.h"
#include <float.h>

/* OpenFormula DELTA, GESTEP and error integrals. Use complementary tails
 * when both endpoints are on the same side of the origin. */
static Value engineering(Call *c) {
  double x = number_at(c, 0), y = number_or(c, 1, 0);
  const char *name = c->function->name;
  if (name[0] == 'D') {
    return value_number(x == y);
  }
  if (name[0] == 'G') {
    return value_number(x >= y);
  }
  if (name[3]) {
    return value_number(erfc(x));
  }
  if (!given(c, 1)) {
    return value_number(erf(x));
  }
  return value_number(x > 0 && y > 0   ? erfc(x) - erfc(y)
                      : x < 0 && y < 0 ? erfc(-y) - erfc(-x)
                                       : erf(y) - erf(x));
}

/* DLMF 19.8, Gauss iteration. Avoid forming the product before taking roots. */
static Value agm(Call *c) {
  double x = number_at(c, 0), y = number_at(c, 1);
  if (x < 0 || y < 0) {
    return bad_number();
  }
  if (x == 0 || y == 0) {
    return value_number(0);
  }
  for (int i = 0; i < 64 && x != y; i++) {
    double a = x / 2 + y / 2;
    y = sqrt(x) * sqrt(y);
    x = a;
  }
  return value_number(x);
}

/* DLMF 5.5 and 5.11, reflection, recurrence and asymptotic series. */
static Value digamma(Call *c) {
  double x = number_at(c, 0), s = 0;
  if (x <= 0) {
    if (x == floor(x)) {
      return bad_number();
    }
    s = -3.14159265358979323846 * cos_pi(x) / sin_pi(x);
    x = 1 - x;
  }
  while (x < 12) {
    s -= 1 / x;
    x++;
  }
  double t = 1 / (x * x);
  return value_number(
      s + log(x) - .5 / x -
      t * (1. / 12 -
           t * (1. / 120 -
                t * (1. / 252 -
                     t * (1. / 240 - t * (1. / 132 - t * (691. / 32760 - t / 12)))))));
}

/* DLMF 5.2, rising factorial including products through negative integers. */
static Value rising(Call *c) {
  double x = number_at(c, 0), n = number_at(c, 1);
  if (n == floor(n) && fabs(n) <= 256) {
    if (x < 0 && x == floor(x) && n > -x) {
      return bad_number();
    }
    double p = 1;
    for (int i = 0; i < fabs(n); i++) {
      if (n > 0) {
        p *= x + i;
      } else if (x == i + 1) {
        return bad_number();
      } else {
        p /= x - i - 1;
      }
    }
    return value_number(p);
  }
  double y = x + n;
  double p = exp(log_gamma(y) - log_gamma(x));
  if ((x < 0 && sin_pi(x) < 0) != (y < 0 && sin_pi(y) < 0)) {
    p = -p;
  }
  return isfinite(p) ? value_number(p) : bad_number();
}

/* DLMF 4.13. Bisect each monotone branch of w exp(w), comparing in
 * logarithms so the negative branch also works for subnormal arguments. */
static Value lambert(Call *c) {
  double x = number_at(c, 0), k = number_or(c, 1, 0);
  if ((k != 0 && k != -1) || x < -1 / exp(1) || (k == -1 && x >= 0)) {
    return bad_number();
  }
  if (x == -1 / exp(1)) {
    return value_number(-1);
  }
  if (k == 0 && fabs(x) < 1e-16) {
    return value_number(x);
  }
  double lo = k == -1 ? -800 : x < 0 ? -1 : 0, hi = k == -1 ? -1 : x < 0 ? 0 : 710;
  double target = log(fabs(x));
  for (int i = 0; i < 128; i++) {
    double w = (lo + hi) / 2;
    if (w == lo || w == hi) {
      break;
    }
    bool below = fabs(w) < 2 ? w * exp(w) < x : log(fabs(w)) + w < target;
    if (fabs(w) < 2 && k == -1) {
      below = !below;
    }
    if (below) {
      lo = w;
    } else {
      hi = w;
    }
  }
  return value_number((lo + hi) / 2);
}

/* Gnumeric manual, GD and REDUCEPI. The principal angle gives the quotient
 * modulo a full turn. Recover the residual from the scaled angle directly. */
static Value angles(Call *c) {
  double x = number_at(c, 0);
  if (c->function->name[0] == 'G') {
    return value_number(2 * atan(tanh(x / 2)));
  }
  int e = choice_or(c, 1, 0);
  if (e < -1 || e > 7) {
    return bad_value();
  }
  int turns = 1 << (e + 1);
  double phase = atan2(sin(x), cos(x));
  int j = (int)round(phase * turns / 6.28318530717958647692);
  if (logical_or(c, 2, false)) {
    return value_number((j + turns) % turns);
  }
  if (fabs(x) <= DBL_MAX / turns) {
    return value_number(atan2(sin(x * turns), cos(x * turns)) / turns);
  }
  return value_number(phase - j * (6.28318530717958647692 / turns));
}

/* Gnumeric manual, INVSUMINV. Scale by the smallest input. */
static Value parallel_sum(Call *c) {
  Numbers a = numbers_from(c, 0, c->count, false);
  if (a.error) {
    return value_error(a.error);
  }
  if (!a.count) {
    return bad_value();
  }
  double m = a.items[0];
  for (int i = 1; i < a.count; i++) {
    m = fmin(m, a.items[i]);
  }
  if (m < 0) {
    return bad_value();
  }
  if (!m) {
    return value_number(0);
  }
  for (int i = 0; i < a.count; i++) {
    a.items[i] = m / a.items[i];
  }
  return value_number(m / sum_of(a.items, a.count));
}

const FormulaFunction formula_special_functions[] = {
    {"DELTA", "n|n", engineering, NULL, false},
    {"GESTEP", "n|n", engineering, NULL, false},
    {"ERF", "n|n", engineering, NULL, false},
    {"ERFC", "n", engineering, NULL, false},
    {"AGM", "nn", agm, NULL, false},
    {"DIGAMMA", "n", digamma, NULL, false},
    {"POCHHAMMER", "nn", rising, NULL, false},
    {"LAMBERTW", "n|n", lambert, NULL, false},
    {"GD", "n", angles, NULL, false},
    {"REDUCEPI", "nn|b", angles, NULL, false},
    {"INVSUMINV", "*r", parallel_sum, NULL, false},
    {NULL, NULL, NULL, NULL, false}};
