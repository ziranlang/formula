#include "functions.h"

/* Public Gnumeric function manual, Statistics: argument order and domains.
 * Densities use the scale conventions in the GSL distribution manual. */
static const double pi = 3.14159265358979323846;

static Value bernoulli(Call *call) {
  double k = number_at(call, 0), p = number_at(call, 1);
  if ((k != 0 && k != 1) || p < 0 || p > 1) {
    return bad_number();
  }
  return value_number(k == 1 ? p : 1 - p);
}

static Value geometric(Call *call) {
  double k = floor(number_at(call, 0)), p = number_at(call, 1);
  if (k < 0 || p <= 0 || p > 1) {
    return bad_number();
  }
  bool cumulative = logical_or(call, 2, false);
  if (p == 1) {
    return value_number(cumulative || k == 0);
  }
  double q = log1p(-p);
  return value_number(cumulative ? -expm1((k + 1) * q) : p * exp(k * q));
}

static Value cauchy(Call *call) {
  double x = number_at(call, 0), a = number_at(call, 1);
  if (a <= 0) {
    return bad_number();
  }
  if (logical_or(call, 2, false)) {
    return value_number(atan2(a, -x) / pi);
  }
  double r = hypot(a, x);
  return value_number((a / r) / pi / r);
}

static Value symmetric(Call *call) {
  double x = fabs(number_at(call, 0)), a = number_at(call, 1);
  if (a <= 0) {
    return bad_number();
  }
  double z = x / a;
  if (call->count == 3) {
    double b = number_at(call, 2);
    if (b <= 0) {
      return bad_number();
    }
    /* Substitute t = |x/a|^b in the integral to normalize the density. */
    return value_number(exp(-pow(z, b) - log_gamma(1 + 1 / b) - log(a) - log(2)));
  }
  double e = exp(-z);
  return value_number(!strcmp(call->function->name, "LAPLACE")
                          ? .5 * e / a
                          : e / ((1 + e) * (1 + e)) / a);
}

static Value pareto(Call *call) {
  double x = number_at(call, 0), a = number_at(call, 1), b = number_at(call, 2);
  if (a <= 0 || b <= 0) {
    return bad_number();
  }
  if (x < b) {
    return value_number(0);
  }
  double ratio = x - b < b ? log1p((x - b) / b) : log(x) - log(b);
  return value_number(exp(log(a) - log(x) - a * ratio));
}

static Value rayleigh(Call *call) {
  double x = number_at(call, 0), a = call->count == 3 ? number_at(call, 1) : 0;
  double sigma = number_at(call, call->count - 1);
  if (sigma <= 0 || a < 0) {
    return bad_number();
  }
  if (x < a || x == 0) {
    return value_number(0);
  }
  /* Divide by the survival probability at a, factoring x²-a² before scaling. */
  double exponent = x == a ? 0 : ((x - a) / sigma) * ((.5 * x + .5 * a) / sigma);
  return value_number(exp(log(x) - 2 * log(sigma) - exponent));
}

/* Gauss-Legendre quadrature (DLMF 3.5), positive roots of P16 and weights. */
typedef double (*Integrand)(double, double, double);

static double integral(Integrand f, double a, double b, double lo, double hi,
                       int panels) {
  static const double nodes[] = {
      .09501250983763744, .2816035507792589, .4580167776572274, .6178762444026438,
      .755404408355003,   .8656312023878318, .9445750230732326, .9894009349916499};
  static const double weights[] = {
      .1894506104550685,  .1826034150449236,  .16915651939500254, .14959598881657673,
      .12462897125553387, .09515851168249278, .06225352393864789, .027152459411754095};
  double h = (hi - lo) / (2 * panels), sum = 0;
  for (int i = 0; i < panels; i++) {
    double mid = lo + (2 * i + 1) * h;
    for (int j = 0; j < 8; j++) {
      double d = h * nodes[j];
      sum += weights[j] * (f(mid - d, a, b) + f(mid + d, a, b));
    }
  }
  return h * sum;
}

static double normal(double x) {
  return .5 * erfc(-x / sqrt(2));
}

static double gaussian(double x, double a, double b) {
  (void)a;
  (void)b;
  return exp(-.5 * x * x);
}

/* Integrate short intervals directly to avoid subtracting close tails. */
static double interval(double x, double y) {
  if (x == y) {
    return 0;
  }
  if (fabs(x - y) * (1 + fabs(x)) < 1) {
    return integral(gaussian, 0, 0, x, y, 1) / sqrt(2 * pi);
  }
  return x + y > 0 ? normal(-x) - normal(-y) : normal(y) - normal(x);
}

static Value normal_range(Call *call) {
  return value_number(interval(number_at(call, 0), number_at(call, 1)));
}

/* Owen (1956), Tables for computing bivariate normal probabilities. Substitute
 * tan(theta) in T and apply the reciprocal identity for slopes above one. */
static double owen_kernel(double theta, double h, double unused) {
  return gaussian(h / cos(theta), 0, unused);
}

static Value owen(Call *call) {
  double h = fabs(number_at(call, 0)), a = fabs(number_at(call, 1));
  double t;
  if (h == 0) {
    t = atan(a) / (2 * pi);
  } else if (a <= 1) {
    t = integral(owen_kernel, h, 0, 0, atan(a), 8) / (2 * pi);
  } else {
    double q = normal(-h), r = normal(-a * h);
    t = .5 * (q + r) - q * r -
        integral(owen_kernel, a * h, 0, 0, atan(1 / a), 8) / (2 * pi);
  }
  return value_number(number_at(call, 1) < 0 ? -t : t);
}

/* Plackett (1954), correlation derivative of the normal CDF. Write |rho|
 * as cos(theta) and rotate to the sum and difference axes. */
static double bivariate_kernel(double theta, double diff, double sum) {
  double u = diff / sin(.5 * theta), v = sum / cos(.5 * theta);
  return exp(-.5 * (u * u + v * v));
}

static Value bivariate(Call *call) {
  double x = number_at(call, 0), y = number_at(call, 1), rho = number_at(call, 2);
  if (fabs(rho) > 1) {
    return bad_number();
  }
  if (rho == 1) {
    return value_number(normal(fmin(x, y)));
  }
  /* Start at independence for positive correlations and at -1 for negative
   * ones. Both integrals then add positive mass, even far into the tails. */
  bool neg = rho < 0;
  double base = neg ? (x > -y ? interval(-y, x) : 0) : normal(x) * normal(y);
  if (rho == 0 || rho == -1) {
    return value_number(base);
  }
  double angle = acos(fabs(rho)), lo = neg ? 0 : angle, hi = neg ? angle : pi / 2;
  double diff = .5 * x - .5 * (neg ? -y : y), sum = .5 * x + .5 * (neg ? -y : y);
  /* Geometrically spaced panels resolve the boundary layer at theta = 0. */
  double area = 0;
  for (int i = 0; i < 52 && hi > lo; i++) {
    double next = diff == 0 || i == 51 ? lo : fmax(lo, hi * .5);
    area += integral(bivariate_kernel, diff, sum, next, hi, 4);
    hi = next;
    if (hi <= fabs(diff) / 40) {
      break;
    }
  }
  return value_number(base + area / (2 * pi));
}

/* Landau (1944), On the energy loss of fast particles by ionisation.
 * Invert exp(s log s) on s = exp(-x-theta cot(theta)+i theta). The
 * exponent s(log s+x) is real there, so only d Im(s)/d theta is needed. */
static double landau_contour(double theta, double x, double unused) {
  (void)unused;
  double q = theta / tan(theta), log_r = -x - q;
  if (log_r > 7) {
    return 0;
  }
  double d = exp(log_r) * theta / sin(theta);
  return d * exp(-d);
}

/* In the right tail use the negative real cut instead. With t = v^4/x,
 * exp(-xt) decays uniformly and the logarithmic endpoint is smoothed. */
static double landau_cut(double v, double x, double unused) {
  (void)unused;
  double z = v * v * v * v, t = z / x;
  return 4 * v * v * v * exp(-z - t * log(t)) * sin(pi * t);
}

static Value landau(Call *call) {
  double x = number_at(call, 0);
  if (x < -8) {
    return value_number(0);
  }
  if (x >= 4) {
    return value_number(integral(landau_cut, x, 0, 0, 3, 12) / pi / x);
  }
  return value_number(integral(landau_contour, x, 0, 0, pi, 32) / pi);
}

const FormulaFunction formula_densities_functions[] = {
    {"BERNOULLI", "nn", bernoulli, NULL, false},
    {"CAUCHY", "nnb", cauchy, NULL, false},
    {"CUM_BIV_NORM_DIST", "nnn", bivariate, NULL, false},
    {"EXPPOWDIST", "nnn", symmetric, NULL, false},
    {"GEOMDIST", "nnb", geometric, NULL, false},
    {"LANDAU", "n", landau, NULL, false},
    {"LAPLACE", "nn", symmetric, NULL, false},
    {"LOGISTIC", "nn", symmetric, NULL, false},
    {"OWENT", "nn", owen, NULL, false},
    {"PARETO", "nnn", pareto, NULL, false},
    {"RAYLEIGH", "nn", rayleigh, NULL, false},
    {"RAYLEIGHTAIL", "nnn", rayleigh, NULL, false},
    {"SNORM.DIST.RANGE", "nn", normal_range, NULL, false},
    {0}};
