#include "functions.h"

/* Argument order and defaults follow the public Gnumeric Random Numbers
 * function manual. Draw only from the host, including in rejection loops. */
enum { ATTEMPTS = 64 };

static const double pi = 3.14159265358979323846;

/* Inverse CDFs and logarithms need an open interval. */
static double uniform(Call *call) {
  const FormulaHost *host = call->context->host;
  if (host->random) {
    for (int i = 0; i < ATTEMPTS; i++) {
      double u = host->random(host->state);
      if (u != 0) {
        return u > 0 && u < 1 ? u : NAN;
      }
    }
  }
  return NAN;
}

static Value quantile(Call *call, const char *name, double u, int count, double a,
                      double b, double c) {
  const FormulaFunction *fn = formula_function(name, strlen(name));
  Value args[] = {value_number(u), value_number(a), value_number(b), value_number(c)};
  Call q = {call->context, fn, count + 1, args, NULL};
  return fn && fn->run && isfinite(u) ? fn->run(&q) : bad_number();
}

/* Inverse transform sampling. The R.Q functions also check parameter domains. */
static Value sample(Call *call) {
  const char *name = call->function->name + 4;
  double u = uniform(call);
  if (!isfinite(u)) {
    return bad_number();
  }
  double a = number_or(call, 0, 0), b = number_or(call, 1, 0),
         c = number_or(call, 2, 1);
  if (!strcmp(name, "BERNOULLI")) {
    return a >= 0 && a <= 1 ? value_number(u < a) : bad_number();
  }
  if (!strcmp(name, "UNIFORM")) {
    return a <= b ? value_number((1 - u) * a + u * b) : bad_number();
  }
  if (!strcmp(name, "CAUCHY")) {
    return a == 0 ? value_number(0) : quantile(call, "R.QCAUCHY", u, 2, 0, a, 0);
  }
  if (!strcmp(name, "NORM") && b == 0) {
    return value_number(a);
  }
  if (!strcmp(name, "LOGNORM") && b == 0) {
    return value_number(exp(a));
  }
  if (!strcmp(name, "NEGBINOM") && (b < 1 || b != floor(b))) {
    return bad_number();
  }
  if (!strcmp(name, "BINOM") || !strcmp(name, "NEGBINOM") || !strcmp(name, "WEIBULL")) {
    double swap = a;
    a = b;
    b = swap;
  }

  static const struct {
    const char *suffix, *inverse;
    int count;
  } laws[] = {{"BETA", "R.QBETA", 2},         {"BINOM", "R.QBINOM", 2},
              {"CHISQ", "R.QCHISQ", 1},       {"EXP", "R.QEXP", 1},
              {"FDIST", "R.QF", 2},           {"GAMMA", "R.QGAMMA", 2},
              {"GEOM", "R.QGEOM", 1},         {"HYPERG", "R.QHYPER", 3},
              {"LOGNORM", "R.QLNORM", 2},     {"NEGBINOM", "R.QNBINOM", 2},
              {"NORM", "R.QNORM", 2},         {"POISSON", "R.QPOIS", 1},
              {"RAYLEIGH", "R.QRAYLEIGH", 1}, {"SNORM", "R.QSNORM", 3},
              {"STDIST", "R.QST", 2},         {"TDIST", "R.QT", 1},
              {"WEIBULL", "R.QWEIBULL", 2}};

  for (size_t i = 0; i < sizeof laws / sizeof *laws; i++) {
    if (!strcmp(name, laws[i].suffix)) {
      return quantile(call, laws[i].inverse, u, laws[i].count, a, b, c);
    }
  }
  return bad_value();
}

static Value discrete(Call *call) {
  View values, weights;
  bool weighted = given(call, 1);
  for (int i = 0; i <= (int)weighted; i++) {
    if (call->args[i].kind != FORMULA_REFERENCE &&
        call->args[i].kind != FORMULA_MATRIX) {
      return bad_value();
    }
    int error = view_of(call->context, call->args[i], i ? &weights : &values);
    if (error) {
      return value_error(error);
    }
  }
  int64_t size = (int64_t)values.rows * values.columns;
  double u = uniform(call);
  if (!isfinite(u) || size < 1 || size > INT32_MAX) {
    return bad_number();
  }
  if (!weighted) {
    return view_item(&values, (int32_t)(u * size));
  }
  if (weights.rows != values.rows || weights.columns != values.columns) {
    return bad_number();
  }
  double sum = 0, correction = 0;
  int32_t selected = -1, last = -1;
  for (int32_t i = 0; i < size; i++) {
    Value w = view_item(&weights, i);
    if (is_error(w)) {
      return w;
    }
    if (w.kind != FORMULA_NUMBER || w.as.number < 0 || w.as.number > 1) {
      return bad_number();
    }
    if (w.as.number > 0) {
      last = i;
      /* Kahan summation for long lists of small probabilities. */
      double term = w.as.number - correction, next = sum + term;
      correction = (next - sum) - term;
      sum = next;
      if (selected < 0 && u < sum) {
        selected = i;
      }
    }
  }
  return fabs(sum - 1) <= 1e-14 ? view_item(&values, selected < 0 ? last : selected)
                                : bad_number();
}

/* Invert the Laplace, logistic, Pareto and type I/II extreme value CDFs
 * (GSL Reference Manual, Random Number Distributions, parameter conventions). */
static Value transform(Call *call) {
  const char *name = call->function->name + 4;
  double a = number_at(call, 0), b = number_or(call, 1, 1), u = uniform(call);
  if (!(a > 0 && b > 0 && isfinite(u))) {
    return bad_number();
  }
  if (!strcmp(name, "LAPLACE")) {
    return value_number(a * (u < .5 ? log(2 * u) : -log(2 * (1 - u))));
  }
  if (!strcmp(name, "LOGISTIC")) {
    return value_number(a * (log(u) - log1p(-u)));
  }
  if (!strcmp(name, "PARETO")) {
    return value_number(b * exp(-log(u) / a));
  }
  double type = number_or(call, 2, 1), x = (log(b) - log(-log(u))) / a;
  return type == 1 ? value_number(x) : type == 2 ? value_number(exp(x)) : bad_number();
}

/* If X has exponential power density proportional to exp(-|x/a|^b),
 * |X/a|^b is Gamma(1/b,1) independently of its sign. */
static Value power_sample(Call *call) {
  double a = number_at(call, 0), b = number_at(call, 1);
  if (a <= 0 || b <= 0) {
    return bad_number();
  }
  Value g = quantile(call, "R.QGAMMA", uniform(call), 2, 1 / b, 1, 0);
  double u = uniform(call);
  return is_error(g) || !isfinite(u)
             ? bad_number()
             : value_number((u < .5 ? -a : a) * pow(g.as.number, 1 / b));
}

/* Kemp (1981), logarithmic series generator, algorithm LK. */
static Value logarithmic(Call *call) {
  double p = number_at(call, 0), v = uniform(call);
  if (!(p > 0 && p < 1 && isfinite(v))) {
    return bad_number();
  }
  if (v >= p) {
    return value_number(1);
  }
  double x = uniform(call) * log1p(-p);
  double log_q = x < -.6931471805599453 ? log1p(-exp(x)) : log(-expm1(x));
  if (!isfinite(x)) {
    return bad_number();
  }
  return value_number(log(v) <= 2 * log_q ? floor(1 + log(v) / log_q)
                      : log(v) > log_q    ? 1
                                          : 2);
}

static Value tail_sample(Call *call) {
  double a = number_at(call, 0), sigma = number_at(call, 1);
  if (sigma <= 0) {
    return bad_number();
  }
  if (!strcmp(call->function->name, "RANDRAYLEIGHTAIL")) {
    /* The squared Rayleigh variate is exponential and memoryless. */
    return a < 0 ? bad_number()
                 : value_number(hypot(a, sigma * sqrt(-2 * log(uniform(call)))));
  }
  /* Robert (1995), Simulation of truncated normal variables. For positive
   * thresholds use an exponential envelope even in the far tail. */
  double z = a / sigma, rate = .5 * z + .5 * hypot(z, 2);
  for (int i = 0; i < ATTEMPTS; i++) {
    double u = uniform(call);
    if (!isfinite(u)) {
      return bad_number();
    }
    if (z <= 0) {
      Value x = quantile(call, "R.QNORM", u, 2, 0, sigma, 0);
      if (is_error(x) || x.as.number >= a) {
        return x;
      }
    } else {
      double shift = -log(u) / rate, delta = shift - 1 / rate;
      double v = uniform(call);
      if (!isfinite(v)) {
        return bad_number();
      }
      if (log(v) <= -.5 * delta * delta) {
        return value_number(a + sigma * shift);
      }
    }
  }
  return bad_number();
}

/* Chambers, Mallows and Stuck (1976), stable variates in the S1 convention.
 * The standard Landau law has scale pi/2 and location log(pi/2). */
static Value stable(Call *call) {
  bool landau = call->count == 0;
  double scale = number_or(call, 0, pi / 2), alpha = number_or(call, 1, 1);
  double beta = number_or(call, 2, landau ? 1 : 0);
  if (scale <= 0 || alpha <= 0 || alpha > 2 || fabs(beta) > 1) {
    return bad_number();
  }
  double u = uniform(call), w = -log(uniform(call));
  double theta = pi * (u - .5);
  if (alpha == 1) {
    double h = pi / 2 + beta * theta;
    double x = h * tan(theta) - beta * log(pi / 2 * w * cos(theta) / h);
    return value_number(scale * (2 / pi) * (x + beta * log(scale)));
  }
  double t = beta * tan(pi / 2 * alpha), angle = alpha * theta + atan(t);
  double factor =
      (log(hypot(1, t)) - log(cos(theta)) + (1 - alpha) * log(cos(theta - angle) / w)) /
      alpha;
  return value_number(scale * sin(angle) * exp(factor));
}

const FormulaFunction formula_random_functions[] = {
    {"RANDBERNOULLI", "n", sample, NULL, true},
    {"RANDBETA", "nn", sample, NULL, true},
    {"RANDBINOM", "nn", sample, NULL, true},
    {"RANDCAUCHY", "n", sample, NULL, true},
    {"RANDCHISQ", "n", sample, NULL, true},
    {"RANDDISCRETE", "r|r", discrete, NULL, true},
    {"RANDEXP", "n", sample, NULL, true},
    {"RANDEXPPOW", "nn", power_sample, NULL, true},
    {"RANDFDIST", "nn", sample, NULL, true},
    {"RANDGAMMA", "nn", sample, NULL, true},
    {"RANDGEOM", "n", sample, NULL, true},
    {"RANDGUMBEL", "nn|n", transform, NULL, true},
    {"RANDHYPERG", "nnn", sample, NULL, true},
    {"RANDLANDAU", "", stable, NULL, true},
    {"RANDLAPLACE", "n", transform, NULL, true},
    {"RANDLEVY", "nn|n", stable, NULL, true},
    {"RANDLOG", "n", logarithmic, NULL, true},
    {"RANDLOGISTIC", "n", transform, NULL, true},
    {"RANDLOGNORM", "nn", sample, NULL, true},
    {"RANDNEGBINOM", "nn", sample, NULL, true},
    {"RANDNORM", "nn", sample, NULL, true},
    {"RANDNORMTAIL", "nn", tail_sample, NULL, true},
    {"RANDPARETO", "nn", transform, NULL, true},
    {"RANDPOISSON", "n", sample, NULL, true},
    {"RANDRAYLEIGH", "n", sample, NULL, true},
    {"RANDRAYLEIGHTAIL", "nn", tail_sample, NULL, true},
    {"RANDSNORM", "|nnn", sample, NULL, true},
    {"RANDSTDIST", "n|n", sample, NULL, true},
    {"RANDTDIST", "n", sample, NULL, true},
    {"RANDUNIFORM", "nn", sample, NULL, true},
    {"RANDWEIBULL", "nn", sample, NULL, true},
    {0}};
