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

/* OpenFormula 6.18 and the public Gnumeric function manual (R.D*, R.P*,
 * R.Q* argument order). Parameters here are scales, including R.DEXP.
 * Spreadsheet EXPON.DIST instead takes a rate. */
typedef enum {
  BETA_LAW,
  GAMMA_LAW,
  LNORM,
  WEIBULL_LAW,
  EXPON,
  CAUCHY,
  GUMBEL,
  RAYLEIGH,
  SNORM,
  ST,
  TUKEY,
  NORM,
  T_LAW,
  F_LAW,
  CHISQ,
  BINOM,
  POIS,
  GEOM,
  NBINOM,
  HYPER
} Law;

typedef struct {
  Law law;
  double a, b, c, ranges;
} Distribution;

static const double circle = 3.14159265358979323846;

/* DLMF 5.12.1 with the Stirling terms grouped before subtraction. */
static double log_beta(double a, double b) {
  return scale_log(a + b) - scale_log(a) - scale_log(b) - a * log1p(b / a) -
         b * log1p(a / b);
}

static Value special(Call *call) {
  const char *name = call->function->name;
  double a = number_at(call, 0);
  if (name[0] == 'B') {
    double b = number_at(call, 1);
    if (a <= 0 || b <= 0) {
      return bad_number();
    }
    double v = log_beta(a, b);
    return value_number(!strcmp(name, "BETA") ? exp(v) : v);
  }
  if (!strcmp(name, "GAMMA")) {
    return a <= 0 && a == floor(a) ? bad_number() : value_number(gamma_function(a));
  }
  return a <= 0 ? bad_number() : value_number(log_gamma(a));
}

/* Hypergeometric law, sampling n without replacement from r successes
 * and b failures. Sum away from the mode by the ratio of successive
 * probabilities, starting at the requested boundary. */
static double log_choose(double n, double k) {
  if (k == 0 || k == n) {
    return 0;
  }
  if (n <= 50) {
    return log(binomial(n, k));
  }
  return -log(n + 1) - log_beta(k + 1, n - k + 1);
}

static double hyper_log(double r, double b, double n, double k) {
  return log_choose(r, k) + log_choose(b, n - k) - log_choose(r + b, n);
}

static double hyper_tail(double r, double b, double n, double k, bool upper) {
  double low = fmax(0, n - b), high = fmin(r, n);
  if (k < low) {
    return upper ? 1 : 0;
  }
  if (k >= high) {
    return upper ? 0 : 1;
  }
  bool up = k >= n * (r / (r + b));
  if (up) {
    k++;
  }
  double term = 1, sum = 1, start = hyper_log(r, b, n, k);
  for (int i = 0; i < 1000000; i++) {
    if ((up ? k >= high : k <= low) || term < 1e-16 * sum) {
      double p = exp(start + log(sum));
      return up == upper ? p : 1 - p;
    }
    if (up) {
      term *= (r - k) / (k + 1) * ((n - k) / (b - n + k + 1));
      k++;
    } else {
      term *= k / (r - k + 1) * ((b - n + k) / (n - k + 1));
      k--;
    }
    sum += term;
  }
  return NAN;
}

/* Gauss-Legendre quadrature (DLMF 3.5). Positive nodes and weights
 * for degree 16, from the roots of P16 and 2/((1-x²)P16'(x)²). */
typedef double (*Integrand)(double, const Distribution *);

static double integrate(Integrand fn, const Distribution *d, double lo, double hi,
                        int pieces) {
  static const double node[] = {
      .09501250983763744, .2816035507792589, .4580167776572274, .6178762444026438,
      .755404408355003,   .8656312023878318, .9445750230732326, .9894009349916499};
  static const double weight[] = {
      .1894506104550685,  .1826034150449236,  .16915651939500254, .14959598881657673,
      .12462897125553387, .09515851168249278, .06225352393864789, .027152459411754095};
  double h = (hi - lo) / (2 * pieces), sum = 0;
  for (int i = 0; i < pieces; i++) {
    double mid = lo + (2 * i + 1) * h;
    for (int j = 0; j < 8; j++) {
      double dx = node[j] * h;
      sum += weight[j] * (fn(mid - dx, d) + fn(mid + dx, d));
    }
  }
  return h * sum;
}

/* Azzalini's skew normal and Azzalini & Capitanio's skew Student law.
 * Substitute tan(theta) in Owen's T integral. Mixing the normal over
 * chi-square scales replaces exp(-u/2) by (1+u/df)^(-df/2). */
static double skew_integrand(double theta, const Distribution *d) {
  double t = d->c / cos(theta);
  return d->law == ST ? exp(-.5 * d->a * log1p(t * t / d->a)) : exp(-.5 * t * t);
}

static double skew_tail(Distribution d, double z, bool upper) {
  double shape = d.law == ST ? d.b : d.a;
  d.c = z;
  if (upper) {
    shape = -shape;
    z = -z;
  }
  if (z == 0) {
    return atan2(1, shape) / circle;
  }
  double base = tail(d.law == ST ? STUDENT : NORMAL, z, d.a, 0, false);
  if (shape == 0) {
    return base;
  }
  if (shape > 0 && z < 0) {
    return integrate(skew_integrand, &d, atan(shape), circle / 2, 32) / circle;
  }
  return base - integrate(skew_integrand, &d, 0, atan(shape), 32) / circle;
}

/* Studentized range (Tukey). Condition on the sample minimum, then
 * average the range CDF over s=sqrt(chi-square/df). The outer variable
 * is sqrt(df)*(s-1), keeping the peak resolved for large df. */
static double range_integrand(double z, const Distribution *d) {
  double p = z > 0 ? tail(NORMAL, z, 0, 0, true) - tail(NORMAL, z + d->c, 0, 0, true)
                   : tail(NORMAL, z + d->c, 0, 0, false) - tail(NORMAL, z, 0, 0, false);
  return .398942280401432678 * exp(-.5 * z * z) * pow(p, d->a - 1);
}

static double range_scale(double u, const Distribution *d) {
  double root = sqrt(d->b), s = 1 + u / root, h = d->b / 2;
  Distribution inner = *d;
  inner.c = s * d->c;
  double p = d->a * integrate(range_integrand, &inner, -10, 10, 12);
  return pow(p, d->ranges) * 2 * exp(scale_log(h) - deviation(h, h * s * s)) /
         (s * root);
}

static double tukey_tail(Distribution d, double x, bool upper) {
  if (x <= 0) {
    return upper ? 1 : 0;
  }
  if (d.a == 2 && d.c == 1) {
    double q = 2 * tail(STUDENT, x / sqrt(2), d.b, 0, true);
    return upper ? q : 1 - q;
  }
  d.ranges = d.c;
  d.c = x;
  double p = integrate(range_scale, &d, -fmin(10, sqrt(d.b)), 10, 12);
  p = fmin(1, p);
  return upper ? 1 - p : p;
}

static bool natural(double n) {
  return n >= 0 && n == floor(n);
}

static bool valid(Distribution d) {
  double a = d.a, b = d.b;
  switch (d.law) {
  case NORM:
  case LNORM:
  case CAUCHY:
  case GUMBEL:
    return b > 0;
  case SNORM:
    return d.c > 0;
  case ST:
  case T_LAW:
  case CHISQ:
  case RAYLEIGH:
  case EXPON:
    return a > 0;
  case TUKEY:
    return a >= 2 && b >= 2 && d.c >= 1;
  case BINOM:
    return natural(a) && b >= 0 && b <= 1;
  case POIS:
    return a >= 0;
  case GEOM:
    return a > 0 && a <= 1;
  case NBINOM:
    return a > 0 && b > 0 && b <= 1;
  case HYPER:
    return natural(a) && natural(b) && natural(d.c) && d.c <= a + b;
  default:
    return a > 0 && b > 0;
  }
}

/* Log densities from the NIST Engineering Statistics Handbook 1.3.6.6
 * and the probability mass definitions. Treat endpoint limits separately. */
static double density_log(Distribution d, double x) {
  double a = d.a, b = d.b, c = d.c, z, h;
  if (d.law >= BINOM && !natural(x)) {
    return -INFINITY;
  }
  switch (d.law) {
  case BETA_LAW:
    if (x < 0 || x > 1) {
      return -INFINITY;
    }
    if (x == 0) {
      return a == 1 ? log(b) : a > 1 ? -INFINITY : INFINITY;
    }
    if (x == 1) {
      return b == 1 ? log(a) : b > 1 ? -INFINITY : INFINITY;
    }
    return beta_log(a, b, x, 1 - x) - log(x) - log1p(-x);
  case CHISQ:
    a /= 2;
    b = 2; /* fall through */
  case GAMMA_LAW:
    if (x < 0) {
      return -INFINITY;
    }
    if (x == 0) {
      return a == 1 ? -log(b) : a > 1 ? -INFINITY : INFINITY;
    }
    return scale_log(a) - deviation(a, x / b) - log(x);
  case LNORM:
  case NORM:
  case SNORM:
    if (d.law == LNORM && x <= 0) {
      return -INFINITY;
    }
    z = d.law == SNORM ? (x - b) / c : ((d.law == LNORM ? log(x) : x) - a) / b;
    h = -.918938533204672742 - .5 * z * z;
    if (d.law == SNORM) {
      return h + log(2 * tail(NORMAL, a * z, 0, 0, false)) - log(c);
    }
    return h - log(b) - (d.law == LNORM ? log(x) : 0);
  case ST:
  case T_LAW:
    h = -.5 * log(a) - log_beta(a / 2, .5) - .5 * (a + 1) * log1p(x * x / a);
    if (d.law == ST) {
      h += log(2 * tail(STUDENT, b * x * sqrt((a + 1) / (a + x * x)), a + 1, 0, false));
    }
    return h;
  case F_LAW:
    if (x < 0) {
      return -INFINITY;
    }
    if (x == 0) {
      return a == 2 ? 0 : a > 2 ? -INFINITY : INFINITY;
    }
    z = x * (a / b);
    return beta_log(a / 2, b / 2, z / (1 + z), 1 / (1 + z)) - log(x);
  case EXPON:
    return x < 0 ? -INFINITY : -log(a) - x / a;
  case CAUCHY:
    z = (x - a) / b;
    return -log(circle) - log(b) - log1p(z * z);
  case GUMBEL:
    z = (x - a) / b;
    return -log(b) - z - exp(-z);
  case RAYLEIGH:
    z = x / a;
    return x <= 0 ? -INFINITY : log(z) - log(a) - .5 * z * z;
  case WEIBULL_LAW:
    if (x < 0) {
      return -INFINITY;
    }
    if (x == 0) {
      return a == 1 ? -log(b) : a > 1 ? -INFINITY : INFINITY;
    }
    return log(a) - log(b) + (a - 1) * log(x / b) - pow(x / b, a);
  case BINOM:
    if (x > a) {
      return -INFINITY;
    }
    if (x == 0) {
      return a == 0 ? 0 : a * log1p(-b);
    }
    if (x == a) {
      return a * log(b);
    }
    return beta_log(x, a - x, b, 1 - b) + log(a / x / (a - x));
  case POIS:
    return x == 0 ? -a : scale_log(x) - deviation(x, a) - log(x);
  case GEOM:
    b = a;
    a = 1; /* fall through */
  case NBINOM:
    if (x == 0) {
      return a * log(b);
    }
    return beta_log(a, x, b, 1 - b) - log(x);
  case HYPER:
    return x > c || x > a || c - x > b ? -INFINITY : hyper_log(a, b, c, x);
  case TUKEY:
    return NAN;
  }
  return NAN;
}

static double probability(Distribution d, double x, bool upper) {
  double a = d.a, b = d.b, c = d.c, z;
  if (d.law >= BINOM) {
    x = floor(x);
  }
  switch (d.law) {
  case SNORM:
    return skew_tail(d, (x - b) / c, upper);
  case ST:
    return skew_tail(d, x, upper);
  case TUKEY:
    return tukey_tail(d, x, upper);
  case CAUCHY:
    return atan2(b, upper ? x - a : a - x) / circle;
  case GUMBEL:
    z = exp((a - x) / b);
    return upper ? -expm1(-z) : exp(-z);
  case NORM:
    return tail(NORMAL, (x - a) / b, 0, 0, upper);
  case T_LAW:
    return tail(STUDENT, x, a, 0, upper);
  default:
    break;
  }
  if (x < 0) {
    return upper ? 1 : 0;
  }
  switch (d.law) {
  case LNORM:
    return tail(NORMAL, (log(x) - a) / b, 0, 0, upper);
  case F_LAW:
    return tail(FISHER, x, a, b, upper);
  case CHISQ:
    return tail(CHI, x, a, 0, upper);
  case GAMMA_LAW:
    return gamma_tail(a, x / b, upper);
  case BETA_LAW:
    return x >= 1 ? !upper : beta_tail(a, b, x, 1 - x, upper);
  case BINOM:
    return binom(a, b, x, upper);
  case POIS:
    return gamma_tail(x + 1, a, !upper);
  case NBINOM:
    return beta_tail(a, x + 1, b, 1 - b, upper);
  case HYPER:
    return hyper_tail(a, b, c, x, upper);
  case EXPON:
    z = x / a;
    break;
  case GEOM:
    z = -(x + 1) * log1p(-a);
    break;
  case WEIBULL_LAW:
    z = pow(x / b, a);
    break;
  case RAYLEIGH:
    z = .5 * (x / a) * (x / a);
    break;
  default:
    return NAN;
  }
  return upper ? exp(-z) : -expm1(-z);
}

/* Generalized inverse: discrete laws take the first integer whose CDF
 * reaches p. Reflect skew laws about their location for left quantiles. */
static double inverse(Distribution d, double p, bool upper) {
  double a = d.a, b = d.b;
  if (p > .5) {
    p = 1 - p;
    upper = !upper;
  }
  double s = upper ? 1 : -1;
  double t = upper ? -log(p) : -log1p(-p);
  switch (d.law) {
  case NORM:
    return a + b * quantile(NORMAL, p, 0, 0, upper);
  case LNORM:
    return p == 0 && !upper ? 0 : exp(a + b * quantile(NORMAL, p, 0, 0, upper));
  case T_LAW:
    return quantile(STUDENT, p, a, 0, upper);
  case CHISQ:
    return quantile(CHI, p, a, 0, upper);
  case F_LAW:
    return quantile(FISHER, p, a, b, upper);
  case GAMMA_LAW:
    return b * quantile(CHI, p, 2 * a, 0, upper) / 2;
  case CAUCHY:
    return p == .5 ? a : a + s * b / tan(circle * p);
  case GUMBEL:
    return a - b * log(upper ? -log1p(-p) : -log(p));
  case RAYLEIGH:
    return a * sqrt(2 * t);
  case EXPON:
    return a * t;
  case WEIBULL_LAW:
    return b * pow(t, 1 / a);
  case BETA_LAW:
    if (p == 0) {
      return upper;
    }
    break;
  case BINOM:
    if (p == 0) {
      return upper ? a : 0;
    }
    break;
  case HYPER:
    if (p == 0) {
      return upper ? fmin(a, d.c) : fmax(0, d.c - b);
    }
    break;
  case SNORM:
    if (b != 0 || d.c != 1) {
      return b + d.c * inverse((Distribution){.law = SNORM, .a = a, .c = 1}, p, upper);
    }
    break;
  default:
    break;
  }
  bool discrete = d.law >= BINOM;
  if (p == 0) {
    return upper || d.law == ST || d.law == SNORM ? NAN : 0;
  }
  double sign = 1;
  if (d.law == ST || d.law == SNORM) {
    double at_zero = probability(d, 0, upper);
    if (p == at_zero) {
      return 0;
    }
    if ((at_zero > p) != upper) {
      if (d.law == ST) {
        d.b = -d.b;
      } else {
        d.a = -d.a;
      }
      sign = -1;
      upper = !upper;
    }
  } else if (discrete) {
    double q = probability(d, 0, upper);
    if (upper ? q <= p : q >= p) {
      return 0;
    }
  }
  double lo = 0, hi = 0;
  for (int i = 0; i < 2200; i++) {
    if (discrete && hi && hi - lo <= 1) {
      return hi;
    }
    double x = hi ? lo + (hi - lo) / 2 : lo ? 2 * lo : 1;
    if (discrete) {
      x = floor(x);
    }
    if (!isfinite(x) || (discrete && x > 9007199254740991.)) {
      return NAN;
    }
    if (x == lo || x == hi) {
      return sign * x;
    }
    double q = probability(d, x, upper);
    if (!isfinite(q)) {
      return NAN;
    }
    if (!discrete && p == q) {
      return sign * x;
    }
    if (upper ? q > p : q < p) {
      lo = x;
    } else {
      hi = x;
    }
  }
  return NAN;
}

static Value result(double x) {
  return isfinite(x) ? value_number(x) : bad_number();
}

/* Laplace's continued fraction for the normal Mills ratio (DLMF 7.9.1).
 * In the far tail keep the Gaussian exponent outside the logarithm. */
static double normal_log_tail(double z) {
  double rest = 0;
  for (int k = 24; k >= 1; k--) {
    rest = k / (z + rest);
  }
  return -.5 * z * z - .918938533204672742 - log(z + rest);
}

/* The R.* manual gives the same optional flags within each group. */
static Value r_law(Call *call, Law law, int parameters) {
  char op = call->function->name[2];
  double x = number_at(call, 0);
  Distribution d = {.law = law,
                    .a = number_at(call, 1),
                    .b = parameters >= 2 ? number_at(call, 2) : 0,
                    .c = parameters >= 3 ? number_or(call, 3, 1) : 0};
  if (!valid(d)) {
    return bad_number();
  }
  int flag = parameters + 1;
  if (op == 'D') {
    double v = density_log(d, x);
    return result(logical_or(call, flag, false) ? v : exp(v));
  }
  bool upper = !logical_or(call, flag, true), logs = logical_or(call, flag + 1, false);
  if (op == 'P') {
    if (logs && (law == NORM || (law == LNORM && x > 0))) {
      double z = ((law == LNORM ? log(x) : x) - d.a) / d.b;
      if (!upper) {
        z = -z;
      }
      if (z >= 10) {
        return result(normal_log_tail(z));
      }
    }
    if (logs && upper && x >= 0) {
      if (law == EXPON) {
        return result(-x / d.a);
      }
      if (law == WEIBULL_LAW) {
        return result(-pow(x / d.b, d.a));
      }
      if (law == RAYLEIGH) {
        return result(-.5 * (x / d.a) * (x / d.a));
      }
    }
    double p = probability(d, x, upper);
    if (logs && p > .5) {
      return result(log1p(-probability(d, x, !upper)));
    }
    return result(logs ? log(p) : p);
  }
  if (logs) {
    if (x > 0) {
      return bad_number();
    }
    if (upper && law == EXPON) {
      return result(-x * d.a);
    }
    if (upper && law == RAYLEIGH) {
      return result(d.a * sqrt(-2 * x));
    }
    if (upper && law == WEIBULL_LAW) {
      return result(d.b * pow(-x, 1 / d.a));
    }
    if (x < -700 && (law == NORM || law == LNORM)) {
      double lo = 10, hi = sqrt(-x) * sqrt(2);
      for (int i = 0; i < 60; i++) {
        double z = lo + (hi - lo) / 2;
        if (normal_log_tail(z) > x) {
          lo = z;
        } else {
          hi = z;
        }
      }
      double q = d.a + (upper ? hi : -hi) * d.b;
      return result(law == NORM ? q : exp(q));
    }
    if (x > -.6931471805599453) {
      x = -expm1(x);
      upper = !upper;
    } else {
      x = exp(x);
    }
  }
  return x < 0 || x > 1 ? bad_number() : result(inverse(d, x, upper));
}

/* OpenFormula BETADIST, BETAINV, GAMMADIST, GAMMAINV, LOGNORMDIST,
 * LOGINV, EXPONDIST, WEIBULL and their Excel dotted spellings. */
static Value continuous(Call *call) {
  const char *name = call->function->name;
  bool inv = strstr(name, "INV") != NULL;
  double x = number_at(call, 0), a = number_or(call, 1, 0);
  double b = name[0] == 'E' ? 1 : number_or(call, 2, 1);
  double shift = 0, width = 1;
  bool cumulative = true;
  Distribution d = {.a = a, .b = b};
  switch (name[0]) {
  case 'B': {
    d.law = BETA_LAW;
    bool modern = !strcmp(name, "BETA.DIST");
    int start = modern ? 4 : 3;
    shift = number_or(call, start, 0);
    width = number_or(call, start + 1, 1) - shift;
    if (width <= 0) {
      return bad_number();
    }
    if (!inv) {
      x = (x - shift) / width;
      if (x < 0 || x > 1) {
        return bad_number();
      }
      cumulative = logical_or(call, modern ? 3 : 5, true);
    }
    break;
  }
  case 'E':
    if (a <= 0 || x < 0) {
      return bad_number();
    }
    d.law = EXPON;
    d.a = 1 / a;
    cumulative = logical_or(call, 2, true);
    break;
  case 'L':
    d.law = LNORM;
    if (x <= 0 || (inv && x >= 1)) {
      return bad_number();
    }
    cumulative = logical_or(call, 3, true);
    break;
  default:
    d.law = name[0] == 'W' ? WEIBULL_LAW : GAMMA_LAW;
    if (x < 0) {
      return bad_number();
    }
    cumulative = logical_or(call, 3, true);
  }
  if (!valid(d)) {
    return bad_number();
  }
  if (inv) {
    return x < 0 || x > 1 ? bad_number() : result(shift + width * inverse(d, x, false));
  }
  if (cumulative) {
    return result(probability(d, x, false));
  }
  double v = density_log(d, x);
  return v == INFINITY ? value_error(FORMULA_ERROR_DIVIDE) : result(exp(v) / width);
}

/* HYPGEOM.DIST takes sample size, successes and population size.
 * NEGBINOM.DIST counts failures before the required successes. */
static Value discrete_dist(Call *call) {
  double k = truncate(number_at(call, 0)), n = truncate(number_at(call, 1));
  if (k < 0 || n < 1) {
    return bad_number();
  }
  Distribution d = {0};
  bool cumulative;
  if (call->function->name[0] == 'H') {
    d.law = HYPER;
    d.a = truncate(number_at(call, 2));
    d.b = truncate(number_at(call, 3)) - d.a;
    d.c = n;
    if (d.a < 1 || k > d.a || k > n || k < n - d.b) {
      return bad_number();
    }
    cumulative = logical_or(call, 4, false);
  } else {
    d.law = NBINOM;
    d.a = n;
    d.b = number_at(call, 2);
    if (d.b == 0) {
      return value_number(0);
    }
    cumulative = logical_or(call, 3, false);
  }
  if (!valid(d)) {
    return bad_number();
  }
  return result(cumulative ? probability(d, k, false) : exp(density_log(d, k)));
}

static Value r_beta(Call *call) {
  return r_law(call, BETA_LAW, 2);
}

static Value r_gamma(Call *call) {
  return r_law(call, GAMMA_LAW, 2);
}

static Value r_lnorm(Call *call) {
  return r_law(call, LNORM, 2);
}

static Value r_weibull(Call *call) {
  return r_law(call, WEIBULL_LAW, 2);
}

static Value r_exp(Call *call) {
  return r_law(call, EXPON, 1);
}

static Value r_cauchy(Call *call) {
  return r_law(call, CAUCHY, 2);
}

static Value r_gumbel(Call *call) {
  return r_law(call, GUMBEL, 2);
}

static Value r_rayleigh(Call *call) {
  return r_law(call, RAYLEIGH, 1);
}

static Value r_snorm(Call *call) {
  return r_law(call, SNORM, 3);
}

static Value r_st(Call *call) {
  return r_law(call, ST, 2);
}

static Value r_tukey(Call *call) {
  return r_law(call, TUKEY, 3);
}

static Value r_norm(Call *call) {
  return r_law(call, NORM, 2);
}

static Value r_t(Call *call) {
  return r_law(call, T_LAW, 1);
}

static Value r_f(Call *call) {
  return r_law(call, F_LAW, 2);
}

static Value r_chisq(Call *call) {
  return r_law(call, CHISQ, 1);
}

static Value r_binom(Call *call) {
  return r_law(call, BINOM, 2);
}

static Value r_pois(Call *call) {
  return r_law(call, POIS, 1);
}

static Value r_geom(Call *call) {
  return r_law(call, GEOM, 1);
}

static Value r_nbinom(Call *call) {
  return r_law(call, NBINOM, 2);
}

static Value r_hyper(Call *call) {
  return r_law(call, HYPER, 3);
}

const FormulaFunction formula_distributions_functions[] = {
    {"BETA", "nn", special, NULL, false},
    {"BETA.DIST", "nnnb|nn", continuous, NULL, false},
    {"BETA.INV", "nnn|nn", continuous, NULL, false},
    {"BETADIST", "nnn|nnb", continuous, NULL, false},
    {"BETAINV", "nnn|nn", continuous, NULL, false},
    {"BETALN", "nn", special, NULL, false},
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
    {"EXPON.DIST", "nnb", continuous, NULL, false},
    {"EXPONDIST", "nnb", continuous, NULL, false},
    {"F.DIST", "nnnb", f_dist, NULL, false},
    {"F.DIST.RT", "nnn", f_rt, NULL, false},
    {"F.INV", "nnn", f_inv, NULL, false},
    {"F.INV.RT", "nnn", f_inv_rt, NULL, false},
    {"F.TEST", "rr", f_test, NULL, false},
    {"FDIST", "nnn|b", f_rt, NULL, false},
    {"FINV", "nnn", f_inv_rt, NULL, false},
    {"FTEST", "rr", f_test, NULL, false},
    {"GAMMA", "n", special, NULL, false},
    {"GAMMA.DIST", "nnnb", continuous, NULL, false},
    {"GAMMA.INV", "nnn", continuous, NULL, false},
    {"GAMMADIST", "nnnb", continuous, NULL, false},
    {"GAMMAINV", "nnn", continuous, NULL, false},
    {"GAMMALN", "n", special, NULL, false},
    {"GAMMALN.PRECISE", "n", special, NULL, false},
    {"GAUSS", "n", gauss, NULL, false},
    {"HYPGEOM.DIST", "nnnnb", discrete_dist, NULL, false},
    {"HYPGEOMDIST", "nnnn|b", discrete_dist, NULL, false},
    {"LEGACY.CHIDIST", "nn", chi_rt, NULL, false},
    {"LEGACY.CHIINV", "nn", chi_inv_rt, NULL, false},
    {"LEGACY.CHITEST", "rr", chi_test, NULL, false},
    {"LEGACY.FDIST", "nnn", f_rt, NULL, false},
    {"LEGACY.FINV", "nnn", f_inv_rt, NULL, false},
    {"LEGACY.NORMSDIST", "n", normal, NULL, false},
    {"LEGACY.NORMSINV", "n", normal_inv, NULL, false},
    {"LEGACY.TDIST", "nnn", student_tail, NULL, false},
    {"LOGINV", "nnn", continuous, NULL, false},
    {"LOGNORM.DIST", "nnnb", continuous, NULL, false},
    {"LOGNORM.INV", "nnn", continuous, NULL, false},
    {"LOGNORMDIST", "n|nnb", continuous, NULL, false},
    {"NEGBINOM.DIST", "nnnb", discrete_dist, NULL, false},
    {"NEGBINOMDIST", "nnn|b", discrete_dist, NULL, false},
    {"NORM.INV", "nnn", normal_inv, NULL, false},
    {"NORM.S.DIST", "nb", normal, NULL, false},
    {"NORM.S.INV", "n", normal_inv, NULL, false},
    {"NORMINV", "nnn", normal_inv, NULL, false},
    {"NORMSDIST", "n", normal, NULL, false},
    {"NORMSINV", "n", normal_inv, NULL, false},
    {"PHI", "n", phi, NULL, false},
    {"POISSON", "nn|b", poisson, NULL, false},
    {"POISSON.DIST", "nnb", poisson, NULL, false},
    {"R.DBETA", "nnn|b", r_beta, NULL, false},
    {"R.DBINOM", "nnn|b", r_binom, NULL, false},
    {"R.DCAUCHY", "nnn|b", r_cauchy, NULL, false},
    {"R.DCHISQ", "nn|b", r_chisq, NULL, false},
    {"R.DEXP", "nn|b", r_exp, NULL, false},
    {"R.DF", "nnn|b", r_f, NULL, false},
    {"R.DGAMMA", "nnn|b", r_gamma, NULL, false},
    {"R.DGEOM", "nn|b", r_geom, NULL, false},
    {"R.DGUMBEL", "nnn|b", r_gumbel, NULL, false},
    {"R.DHYPER", "nnnn|b", r_hyper, NULL, false},
    {"R.DLNORM", "nnn|b", r_lnorm, NULL, false},
    {"R.DNBINOM", "nnn|b", r_nbinom, NULL, false},
    {"R.DNORM", "nnn|b", r_norm, NULL, false},
    {"R.DPOIS", "nn|b", r_pois, NULL, false},
    {"R.DRAYLEIGH", "nn|b", r_rayleigh, NULL, false},
    {"R.DSNORM", "nnnn|b", r_snorm, NULL, false},
    {"R.DST", "nnn|b", r_st, NULL, false},
    {"R.DT", "nn|b", r_t, NULL, false},
    {"R.DWEIBULL", "nnn|b", r_weibull, NULL, false},
    {"R.PBETA", "nnn|bb", r_beta, NULL, false},
    {"R.PBINOM", "nnn|bb", r_binom, NULL, false},
    {"R.PCAUCHY", "nnn|bb", r_cauchy, NULL, false},
    {"R.PCHISQ", "nn|bb", r_chisq, NULL, false},
    {"R.PEXP", "nn|bb", r_exp, NULL, false},
    {"R.PF", "nnn|bb", r_f, NULL, false},
    {"R.PGAMMA", "nnn|bb", r_gamma, NULL, false},
    {"R.PGEOM", "nn|bb", r_geom, NULL, false},
    {"R.PGUMBEL", "nnn|bb", r_gumbel, NULL, false},
    {"R.PHYPER", "nnnn|bb", r_hyper, NULL, false},
    {"R.PLNORM", "nnn|bb", r_lnorm, NULL, false},
    {"R.PNBINOM", "nnn|bb", r_nbinom, NULL, false},
    {"R.PNORM", "nnn|bb", r_norm, NULL, false},
    {"R.PPOIS", "nn|bb", r_pois, NULL, false},
    {"R.PRAYLEIGH", "nn|bb", r_rayleigh, NULL, false},
    {"R.PSNORM", "nnnn|bb", r_snorm, NULL, false},
    {"R.PST", "nnn|bb", r_st, NULL, false},
    {"R.PT", "nn|bb", r_t, NULL, false},
    {"R.PTUKEY", "nnn|nbb", r_tukey, NULL, false},
    {"R.PWEIBULL", "nnn|bb", r_weibull, NULL, false},
    {"R.QBETA", "nnn|bb", r_beta, NULL, false},
    {"R.QBINOM", "nnn|bb", r_binom, NULL, false},
    {"R.QCAUCHY", "nnn|bb", r_cauchy, NULL, false},
    {"R.QCHISQ", "nn|bb", r_chisq, NULL, false},
    {"R.QEXP", "nn|bb", r_exp, NULL, false},
    {"R.QF", "nnn|bb", r_f, NULL, false},
    {"R.QGAMMA", "nnn|bb", r_gamma, NULL, false},
    {"R.QGEOM", "nn|bb", r_geom, NULL, false},
    {"R.QGUMBEL", "nnn|bb", r_gumbel, NULL, false},
    {"R.QHYPER", "nnnn|bb", r_hyper, NULL, false},
    {"R.QLNORM", "nnn|bb", r_lnorm, NULL, false},
    {"R.QNBINOM", "nnn|bb", r_nbinom, NULL, false},
    {"R.QNORM", "nnn|bb", r_norm, NULL, false},
    {"R.QPOIS", "nn|bb", r_pois, NULL, false},
    {"R.QRAYLEIGH", "nn|bb", r_rayleigh, NULL, false},
    {"R.QSNORM", "nnnn|bb", r_snorm, NULL, false},
    {"R.QST", "nnn|bb", r_st, NULL, false},
    {"R.QT", "nn|bb", r_t, NULL, false},
    {"R.QTUKEY", "nnn|nbb", r_tukey, NULL, false},
    {"R.QWEIBULL", "nnn|bb", r_weibull, NULL, false},
    {"T.DIST", "nnb", student, NULL, false},
    {"T.DIST.2T", "nn", student_tail, NULL, false},
    {"T.DIST.RT", "nn", student_tail, NULL, false},
    {"T.INV", "nn", student_inv, NULL, false},
    {"T.INV.2T", "nn", student_inv, NULL, false},
    {"TDIST", "nnn", student_tail, NULL, false},
    {"TINV", "nn", student_inv, NULL, false},
    {"WEIBULL", "nnnb", continuous, NULL, false},
    {"WEIBULL.DIST", "nnnb", continuous, NULL, false},
    {"Z.TEST", "rn|n", z_test, NULL, false},
    {"ZTEST", "rn|n", z_test, NULL, false},
    {NULL, NULL, NULL, NULL, false}};
