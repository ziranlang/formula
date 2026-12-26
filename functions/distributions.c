#include "functions.h"

/* OpenFormula 1.3 part 4, statistical functions, and Microsoft's Excel
 * statistical function definitions. Compute small tails directly, including
 * when finding the inverse of a distribution. */

/* log(a^a exp(-a)/Gamma(a)), Stirling series (DLMF 5.11.1). */
static double scale_log(double a) {
  if (a < 16) {
    return a * log(a) - a - log_gamma(a);
  }
  double r = 1 / (a * a);
  return .5 * log(a) - .918938533204672742 -
         (1. / 12 - r * (1. / 360 - r * (1. / 1260 - r * (1. / 1680 - r / 1188)))) / a;
}

/* x-a-a log(x/a), expanding log(1+u) near its point of cancellation. */
static double deviation(double a, double x) {
  double u = (x - a) / a;
  if (fabs(u) > .125) {
    return x - a - a * (log(x) - log(a));
  }
  double s = 0;
  for (int k = 20; k >= 2; k--) {
    s = 1. / k - u * s;
  }
  return a * u * u * s;
}

/* Modified Lentz continued fraction update, DLMF 3.10. */
static double nonzero(double x) {
  return fabs(x) < 1e-280 ? 1e-280 : x;
}

static double step(double num, double den, double *c, double *d) {
  *c = nonzero(den + num / *c);
  *d = 1 / nonzero(den + num * *d);
  return *c * *d;
}

/* Regularized incomplete gamma: lower series and upper continued fraction,
 * DLMF 8.7.1 and 8.9.2. */
static double gamma_tail(double a, double x, bool upper) {
  if (x == 0) {
    return upper ? 1 : 0;
  }
  if (isnan(x)) {
    return NAN;
  }
  if (!isfinite(x)) {
    return upper ? 0 : 1;
  }
  double factor = exp(scale_log(a) - deviation(a, x));
  if (x < a + 1) {
    double sum = 1, term = 1;
    for (int i = 1; i <= 300000; i++) {
      term *= x / (a + i);
      sum += term;
      if (term <= 1e-16 * sum) {
        double p = factor * (sum / a);
        return upper ? 1 - p : p;
      }
    }
  } else {
    double b = x - a + 1, c = 1e280, d = 1 / b, f = d;
    for (int i = 1; i <= 100000; i++) {
      double delta = step(i * (a - i), b + 2 * i, &c, &d);
      f *= delta;
      if (fabs(delta - 1) < 5e-16) {
        return upper ? factor * f : 1 - factor * f;
      }
    }
  }
  return NAN;
}

/* x^a (1-x)^b / B(a,b) in logs. The two linear terms of the
 * deviations cancel. Keep both x and its complement for skewed tails. */
static double beta_log(double a, double b, double x, double y) {
  double n = a + b;
  return scale_log(a) + scale_log(b) - scale_log(n) - deviation(a, n * x) -
         deviation(b, n * y);
}

/* Regularized incomplete beta, symmetry and continued fraction, DLMF
 * 8.17.4 and 8.17.22–23. */
static double beta_tail(double a, double b, double x, double y, bool upper) {
  if (x == 0 || y == 0) {
    return (x == 0) == upper ? 1 : 0;
  }
  if (x > (a + 1) / (a + b + 2)) {
    double swap = a;
    a = b;
    b = swap;
    swap = x;
    x = y;
    y = swap;
    upper = !upper;
  }
  double c = 1, d = 1 / nonzero(1 - (a + b) * x / (a + 1)), f = d;
  for (int i = 1; i <= 100000; i++) {
    double k = a + 2 * i;
    f *= step((i / k) * ((b - i) / (k - 1)) * x, 1, &c, &d);
    double delta = step(-((a + i) / k) * ((a + b + i) / (k + 1)) * x, 1, &c, &d);
    f *= delta;
    if (fabs(delta - 1) < 5e-16) {
      double p = exp(beta_log(a, b, x, y)) * (f / a);
      return upper ? 1 - p : p;
    }
  }
  return NAN;
}

typedef enum { NORMAL, STUDENT, CHI, FISHER } Family;

/* NIST Engineering Statistics Handbook 1.3.6.6. Student and Fisher
 * probabilities follow by transforming the squared variate or variance
 * ratio to a beta variate. */
static double tail(Family family, double x, double a, double b, bool upper) {
  if (family == NORMAL || family == STUDENT) {
    double p;
    if (family == NORMAL) {
      p = gamma_tail(.5, .5 * x * x, true);
    } else {
      double r = x * x / a;
      p = beta_tail(a / 2, .5, 1 / (1 + r), r > 1 ? 1 - 1 / (1 + r) : r / (1 + r),
                    false);
    }
    return (x < 0) == upper ? 1 - .5 * p : .5 * p;
  }
  if (family == CHI) {
    return gamma_tail(a / 2, x / 2, upper);
  }
  double r = x * (a / b);
  return beta_tail(a / 2, b / 2, r > 1 ? 1 - 1 / (1 + r) : r / (1 + r), 1 / (1 + r),
                   upper);
}

/* Bracket by powers of two then bisect the smaller tail. Symmetry
 * reduces signed quantiles to a search on the positive half line. */
static double quantile(Family family, double p, double a, double b, bool upper) {
  if (p > .5) {
    p = 1 - p;
    upper = !upper;
  }
  double sign = 1;
  if (family == NORMAL || family == STUDENT) {
    if (p == .5) {
      return 0;
    }
    if (!upper) {
      sign = -1;
    }
    upper = true;
  }
  if (p == 0) {
    return upper ? NAN : 0;
  }
  double lo = 0, hi = 0;
  for (int i = 0; i < 2200; i++) {
    double x = hi ? lo + (hi - lo) / 2 : lo ? 2 * lo : 1;
    if (!isfinite(x)) {
      return NAN;
    }
    if (x == lo || x == hi) {
      return sign * x;
    }
    double q = tail(family, x, a, b, upper);
    if (!isfinite(q)) {
      return NAN;
    }
    if (q == p) {
      return sign * x;
    }
    if ((q > p) == upper) {
      lo = x;
    } else {
      hi = x;
    }
  }
  return NAN;
}

static Value normal(Call *c) {
  double x = number_at(c, 0);
  return value_number(logical_or(c, 1, true) ? tail(NORMAL, x, 0, 0, false)
                                             : .398942280401432678 * exp(-.5 * x * x));
}

static Value phi(Call *c) {
  double x = number_at(c, 0);
  return value_number(.398942280401432678 * exp(-.5 * x * x));
}

static Value gauss(Call *c) {
  double x = number_at(c, 0);
  return value_number((x < 0 ? -.5 : .5) * gamma_tail(.5, .5 * x * x, false));
}

static Value normal_inv(Call *c) {
  double p = number_at(c, 0), sd = number_or(c, 2, 1);
  if (p <= 0 || p >= 1 || sd <= 0) {
    return bad_number();
  }
  return value_number(number_or(c, 1, 0) + sd * quantile(NORMAL, p, 0, 0, false));
}

static Value student(Call *c) {
  double x = number_at(c, 0), a = truncate(number_at(c, 1));
  if (a < 1) {
    return bad_number();
  }
  if (logical_or(c, 2, true)) {
    return value_number(tail(STUDENT, x, a, 0, false));
  }
  double h = a / 2;
  return value_number(exp(scale_log(h) + scale_log(.5) - scale_log(h + .5) +
                          h * log1p(.5 / h) + .5 * log1p(2 * h) - .5 * log(a) -
                          (h + .5) * log1p(x * x / a)));
}

static Value student_tail(Call *c) {
  double x = number_at(c, 0), a = truncate(number_at(c, 1));
  int tails = choice_or(c, 2, strcmp(c->function->name, "T.DIST.2T") == 0 ? 2 : 1);
  if (a < 1 || tails < 1 || tails > 2 || (x < 0 && (tails == 2 || c->count == 3))) {
    return bad_number();
  }
  return value_number(tails * tail(STUDENT, x, a, 0, true));
}

static Value student_inv(Call *c) {
  double p = number_at(c, 0), a = truncate(number_at(c, 1));
  bool two = strcmp(c->function->name, "T.INV") != 0;
  if (a < 1 || p <= 0 || p > 1 || (!two && p == 1)) {
    return bad_number();
  }
  return value_number(quantile(STUDENT, two ? p / 2 : p, a, 0, two));
}

/* Chi-square and F have nonnegative support. At zero use the limit
 * of the density, which is singular for one numerator degree of freedom. */
static Value positive(Call *c, Family family, bool inverse, bool upper) {
  double x = number_at(c, 0), a = truncate(number_at(c, 1));
  bool chi = family == CHI;
  double b = chi ? 1 : truncate(number_at(c, 2));
  if (a < 1 || b < 1 || a >= 1e10 || b >= 1e10) {
    return bad_number();
  }
  if (x <= 0 && !strcmp(c->function->name, "LEGACY.CHIDIST")) {
    return value_number(1);
  }
  if (x <= 0 && !strcmp(c->function->name, "CHISQDIST")) {
    return value_number(0);
  }
  if (x < 0 && c->count == 4 && !strcmp(c->function->name, "FDIST")) {
    return value_number(0);
  }
  if (x < 0) {
    return bad_number();
  }
  if (inverse) {
    if (x > 1 || x == (upper ? 0 : 1)) {
      return bad_number();
    }
    return value_number(quantile(family, x, a, b, upper));
  }
  if (upper || logical_or(c, chi ? 2 : 3, true)) {
    return value_number(tail(family, x, a, b, upper));
  }
  if (x == 0) {
    return a < 2 ? value_error(FORMULA_ERROR_DIVIDE)
                 : value_number(a > 2 ? 0
                                : chi ? .5
                                      : 1);
  }
  double r = x * (a / b);
  double density =
      chi ? scale_log(a / 2) - deviation(a / 2, x / 2)
          : beta_log(a / 2, b / 2, r > 1 ? 1 - 1 / (1 + r) : r / (1 + r), 1 / (1 + r));
  return value_number(exp(density - log(x)));
}

static Value chi_dist(Call *c) {
  return positive(c, CHI, false, false);
}

static Value chi_rt(Call *c) {
  return positive(c, CHI, false, true);
}

static Value chi_inv(Call *c) {
  return positive(c, CHI, true, false);
}

static Value chi_inv_rt(Call *c) {
  return positive(c, CHI, true, true);
}

static Value f_dist(Call *c) {
  return positive(c, FISHER, false, false);
}

static Value f_rt(Call *c) {
  /* Excel FDIST has three arguments. OpenFormula also defines a fourth
   * argument selecting the density or the lower cumulative probability. */
  return positive(c, FISHER, false, c->count == 3);
}

static Value f_inv(Call *c) {
  return positive(c, FISHER, true, false);
}

static Value f_inv_rt(Call *c) {
  return positive(c, FISHER, true, true);
}

/* DLMF 8.17.5, binomial sums. For the mass use the beta density
 * factor with a=k and b=n-k, multiplied by n/(k*(n-k)). */
static double binom(double n, double p, double k, bool upper) {
  if (k < 0) {
    return upper ? 1 : 0;
  }
  if (k >= n) {
    return upper ? 0 : 1;
  }
  /* Exact fair-coin cutoffs keep the discrete inverse on the lower
   * step when alpha equals the cumulative probability. */
  if (p == .5 && n <= 53) {
    double sum = 0;
    for (int i = 0; i <= k; i++) {
      sum += binomial(n, i);
    }
    double q = sum / pow(2, n);
    return upper ? 1 - q : q;
  }
  return beta_tail(k + 1, n - k, p, 1 - p, !upper);
}

static double mass(double n, double p, double k) {
  if (k == 0) {
    return n == 0 ? 1 : exp(n * log1p(-p));
  }
  if (k == n) {
    return pow(p, n);
  }
  if (p == 0 || p == 1) {
    return 0;
  }
  return exp(beta_log(k, n - k, p, 1 - p)) * (n / k / (n - k));
}

static Value binom_dist(Call *c) {
  double k = truncate(number_at(c, 0)), n = truncate(number_at(c, 1)),
         p = number_at(c, 2);
  if (k < 0 || k > n || p < 0 || p > 1) {
    return bad_number();
  }
  return value_number(logical_or(c, 3, true) ? binom(n, p, k, false) : mass(n, p, k));
}

static Value binom_range(Call *c) {
  double n = truncate(number_at(c, 0)), p = number_at(c, 1),
         k = truncate(number_at(c, 2)), end = truncate(number_or(c, 3, k));
  if (k < 0 || end < k || end > n || p < 0 || p > 1) {
    return bad_number();
  }
  if (k == end) {
    return value_number(mass(n, p, k));
  }
  return value_number(k > n * p ? binom(n, p, k - 1, true) - binom(n, p, end, true)
                                : binom(n, p, end, false) - binom(n, p, k - 1, false));
}

static Value binom_inv(Call *c) {
  double n = truncate(number_at(c, 0)), p = number_at(c, 1), alpha = number_at(c, 2);
  if (n < 0 || p < 0 || p > 1 || alpha < 0 || alpha > 1) {
    return bad_number();
  }
  if (!strcmp(c->function->name, "BINOM.INV") &&
      (alpha == 0 || alpha == 1 || p == 0 || p == 1)) {
    return bad_number();
  }
  if (alpha == 0 || p == 0) {
    return value_number(0);
  }
  if (alpha == 1 || p == 1) {
    return value_number(n);
  }
  double lo = 0, hi = n;
  while (lo < hi) {
    double mid = floor(lo + (hi - lo) / 2);
    if (mid >= hi || mid + 1 == mid) {
      return bad_number();
    }
    double q = binom(n, p, mid, false);
    if (!isfinite(q)) {
      return bad_number();
    }
    if (q >= alpha) {
      hi = mid;
    } else {
      lo = mid + 1;
    }
  }
  return value_number(lo);
}

/* Poisson sum as the upper incomplete gamma, DLMF 8.4.10. */
static Value poisson(Call *c) {
  double k = truncate(number_at(c, 0)), mean = number_at(c, 1);
  if (k < 0 || mean < 0) {
    return bad_number();
  }
  if (logical_or(c, 2, true)) {
    return value_number(gamma_tail(k + 1, mean, true));
  }
  if (k == 0 || mean == 0) {
    return value_number(k == 0 ? exp(-mean) : 0);
  }
  return value_number(exp(scale_log(k) - deviation(k, mean)) / k);
}

/* OpenFormula ZTEST and FTEST. Z is one-sided. The variance ratio
 * test counts both tails, regardless of the order of the samples. */
static double variance(Numbers s) {
  return squares_around(s.items, s.count, mean_of(s.items, s.count)) / (s.count - 1);
}

static Value z_test(Call *c) {
  Numbers s = numbers_from(c, 0, 1, false);
  if (s.error) {
    return value_error(s.error);
  }
  if (!s.count) {
    return value_error(FORMULA_ERROR_MISSING);
  }
  if (s.count == 1 && !given(c, 2)) {
    return value_error(FORMULA_ERROR_DIVIDE);
  }
  double sd = given(c, 2) ? number_at(c, 2) : sqrt(variance(s));
  if (sd < 0) {
    return bad_number();
  }
  if (sd == 0) {
    return value_error(FORMULA_ERROR_DIVIDE);
  }
  double z = (mean_of(s.items, s.count) - number_at(c, 1)) / (sd / sqrt(s.count));
  return value_number(tail(NORMAL, z, 0, 0, true));
}

static Value f_test(Call *c) {
  Numbers s = numbers_from(c, 0, 1, false), t = numbers_from(c, 1, 2, false);
  if (s.error || t.error) {
    return value_error(s.error ? s.error : t.error);
  }
  if (s.count < 2 || t.count < 2) {
    return value_error(FORMULA_ERROR_DIVIDE);
  }
  double x = variance(s), y = variance(t);
  if (x == 0 || y == 0) {
    return value_error(FORMULA_ERROR_DIVIDE);
  }
  double p = tail(FISHER, x / y, s.count - 1, t.count - 1, false);
  if (p > .5) {
    p = tail(FISHER, x / y, s.count - 1, t.count - 1, true);
  }
  return value_number(2 * p);
}

/* Pearson's chi-square statistic, OpenFormula LEGACY.CHITEST. */
static Value chi_test(Call *c) {
  View a, b;
  int e = view_of(c->context, c->args[0], &a);
  if (!e) {
    e = view_of(c->context, c->args[1], &b);
  }
  if (e) {
    return value_error(e);
  }
  if (a.rows != b.rows || a.columns != b.columns) {
    return value_error(FORMULA_ERROR_MISSING);
  }
  double df = (a.rows > 1 ? a.rows - 1 : 1.) * (a.columns > 1 ? a.columns - 1 : 1.);
  double sum = 0;
  int64_t count = 0;
  for (int i = 0; i < a.rows; i++) {
    for (int j = 0; j < a.columns; j++) {
      Value x = view_at(&a, i, j), y = view_at(&b, i, j);
      if (is_error(x) || is_error(y)) {
        return is_error(x) ? x : y;
      }
      if (x.kind != FORMULA_NUMBER || y.kind != FORMULA_NUMBER) {
        continue;
      }
      if (y.as.number == 0) {
        return value_error(FORMULA_ERROR_DIVIDE);
      }
      if (y.as.number < 0) {
        return bad_number();
      }
      double d = x.as.number - y.as.number;
      sum += d * (d / y.as.number);
      count++;
    }
  }
  if (count < 2) {
    return value_error(FORMULA_ERROR_MISSING);
  }
  if (a.rows == 1 || a.columns == 1) {
    df = count - 1;
  }
  return value_number(tail(CHI, sum, df, 0, true));
}

/* Excel CONFIDENCE.NORM and CONFIDENCE.T, half-width of a two-sided
 * confidence interval for the mean. */
static Value confidence(Call *c) {
  double alpha = number_at(c, 0), sd = number_at(c, 1), n = truncate(number_at(c, 2));
  bool t = strcmp(c->function->name, "CONFIDENCE.T") == 0;
  if (alpha <= 0 || alpha >= 1 || sd <= 0 || n < 1) {
    return bad_number();
  }
  if (t && n == 1) {
    return value_error(FORMULA_ERROR_DIVIDE);
  }
  return value_number(quantile(t ? STUDENT : NORMAL, alpha / 2, n - 1, 0, true) *
                      (sd / sqrt(n)));
}

const FormulaFunction formula_distributions_functions[] = {
    {"BINOM.DIST", "nnnb", binom_dist, NULL, false},
    {"BINOM.DIST.RANGE", "nnn|n", binom_range, NULL, false},
    {"BINOM.INV", "nnn", binom_inv, NULL, false},
    {"BINOMDIST", "nnnb", binom_dist, NULL, false},
    {"CHIDIST", "nn", chi_rt, NULL, false},
    {"CHIINV", "nn", chi_inv_rt, NULL, false},
    {"CHISQ.DIST", "nnb", chi_dist, NULL, false},
    {"CHISQ.DIST.RT", "nn", chi_rt, NULL, false},
    {"CHISQ.INV", "nn", chi_inv, NULL, false},
    {"CHISQ.INV.RT", "nn", chi_inv_rt, NULL, false},
    {"CHISQ.TEST", "rr", chi_test, NULL, false},
    {"CHISQDIST", "nn|b", chi_dist, NULL, false},
    {"CHISQINV", "nn", chi_inv, NULL, false},
    {"CHITEST", "rr", chi_test, NULL, false},
    {"CONFIDENCE", "nnn", confidence, NULL, false},
    {"CONFIDENCE.NORM", "nnn", confidence, NULL, false},
    {"CONFIDENCE.T", "nnn", confidence, NULL, false},
    {"CRITBINOM", "nnn", binom_inv, NULL, false},
    {"F.DIST", "nnnb", f_dist, NULL, false},
    {"F.DIST.RT", "nnn", f_rt, NULL, false},
    {"F.INV", "nnn", f_inv, NULL, false},
    {"F.INV.RT", "nnn", f_inv_rt, NULL, false},
    {"F.TEST", "rr", f_test, NULL, false},
    {"FDIST", "nnn|b", f_rt, NULL, false},
    {"FINV", "nnn", f_inv_rt, NULL, false},
    {"FTEST", "rr", f_test, NULL, false},
    {"GAUSS", "n", gauss, NULL, false},
    {"LEGACY.CHIDIST", "nn", chi_rt, NULL, false},
    {"LEGACY.CHIINV", "nn", chi_inv_rt, NULL, false},
    {"LEGACY.CHITEST", "rr", chi_test, NULL, false},
    {"LEGACY.FDIST", "nnn", f_rt, NULL, false},
    {"LEGACY.FINV", "nnn", f_inv_rt, NULL, false},
    {"LEGACY.NORMSDIST", "n", normal, NULL, false},
    {"LEGACY.NORMSINV", "n", normal_inv, NULL, false},
    {"LEGACY.TDIST", "nnn", student_tail, NULL, false},
    {"NORM.INV", "nnn", normal_inv, NULL, false},
    {"NORM.S.DIST", "nb", normal, NULL, false},
    {"NORM.S.INV", "n", normal_inv, NULL, false},
    {"NORMINV", "nnn", normal_inv, NULL, false},
    {"NORMSDIST", "n", normal, NULL, false},
    {"NORMSINV", "n", normal_inv, NULL, false},
    {"PHI", "n", phi, NULL, false},
    {"POISSON", "nn|b", poisson, NULL, false},
    {"POISSON.DIST", "nnb", poisson, NULL, false},
    {"T.DIST", "nnb", student, NULL, false},
    {"T.DIST.2T", "nn", student_tail, NULL, false},
    {"T.DIST.RT", "nn", student_tail, NULL, false},
    {"T.INV", "nn", student_inv, NULL, false},
    {"T.INV.2T", "nn", student_inv, NULL, false},
    {"TDIST", "nnn", student_tail, NULL, false},
    {"TINV", "nn", student_inv, NULL, false},
    {"Z.TEST", "rn|n", z_test, NULL, false},
    {"ZTEST", "rn|n", z_test, NULL, false},
    {NULL, NULL, NULL, NULL, false}};
