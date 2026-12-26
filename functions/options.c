#include "functions.h"

/* Gnumeric user manual, Financial Derivatives. Rates, carries and volatilities
 * are annual fractions. Use the spreadsheet argument order (volatility before
 * carry for BAW, seven numeric arguments for the simple chooser). */
static int side(Value flag, unsigned i) {
  if (flag.length <= i) {
    return 0;
  }
  char ch = flag.as.text[i];
  return ch == 'c' || ch == 'C' ? 1 : ch == 'p' || ch == 'P' ? -1 : 0;
}

static Value price(double x) {
  return isfinite(x) ? value_number(x) : bad_number();
}

static double normal(double x) {
  return .5 * erfc(-x / sqrt(2));
}

static double density(double x) {
  return .39894228040143268 * exp(-.5 * x * x);
}

/* Black (1976), with forward price f and total standard deviation w. */
static double black(int q, double f, double k, double w) {
  if (!q || f < 0 || k < 0 || w < 0) {
    return NAN;
  }
  if (!w || !f || !k) {
    return fmax(q * (f - k), 0);
  }
  double d = log(f / k) / w + w / 2;
  return q * (f * normal(q * d) - k * normal(q * (d - w)));
}

static double european(int q, double s, double k, double t, double r, double v,
                       double b) {
  return exp(-r * t) * black(q, s * exp(b * t), k, v * sqrt(t));
}

/* Generalized Black-Scholes and its partial derivatives, Haug, The Complete
 * Guide to Option Pricing Formulas. Zero carry denotes a futures contract. */
static Value bs(Call *c) {
  const char *name = c->function->name + 6;
  int i = strcmp(name, "_GAMMA") && strcmp(name, "_VEGA");
  int q = i ? side(c->args[0], 0) : 1;
  double s = number_at(c, i), k = number_at(c, i + 1), t = number_at(c, i + 2),
         r = number_at(c, i + 3), v = number_at(c, i + 4), b = number_or(c, i + 5, 0);
  if (!q || s < 0 || k < 0 || t < 0 || v < 0) {
    return bad_number();
  }
  double p = european(q, s, k, t, r, v, b);
  if (!*name) {
    return price(p);
  }
  double w = v * sqrt(t), d = (log(s / k) + b * t) / w + w / 2,
         carry = exp((b - r) * t);
  double delta = q * carry * normal(q * d);
  if (!strcmp(name, "_DELTA")) {
    return price(delta);
  }
  if (!strcmp(name, "_CARRYCOST")) {
    return price(t * s * delta);
  }
  if (!strcmp(name, "_RHO")) {
    return price(b == 0 ? -t * p : q * t * k * exp(-r * t) * normal(q * (d - w)));
  }
  if (!strcmp(name, "_GAMMA")) {
    return price(carry * density(d) / (s * w));
  }
  if (!strcmp(name, "_VEGA")) {
    return price(s * carry * density(d) * sqrt(t));
  }
  return price(r * p - b * s * delta - s * carry * density(d) * v / (2 * sqrt(t)));
}

/* Garman-Kohlhagen currency carry, French's separate calendar and trading
 * clocks, Rubinstein forward start and executive forfeiture (Haug). */
static Value variants(Call *c) {
  int q = side(c->args[0], 0);
  double s = number_at(c, 1), k = number_at(c, 2), t = number_at(c, 3),
         a = number_at(c, 4), b = number_at(c, 5), v = number_at(c, 6);
  if (!q || s < 0 || k < 0 || t < 0) {
    return bad_number();
  }
  const char *name = c->function->name + 4;
  if (*name == 'G') {
    return price(european(q, s, k, t, a, v, a - b));
  }
  double last = number_at(c, 7);
  if (*name == 'E') {
    return last < 0 ? bad_number() : price(european(q, s, k, t, a + last, b, v));
  }
  if (a < 0 || v < 0) {
    return bad_number();
  }
  if (name[1] == 'R') {
    return price(exp(-b * a) * black(q, s * exp(last * a), k, v * sqrt(t)));
  }
  return a < t ? bad_number()
               : price(s * exp((last - b) * t) * european(q, 1, k, a - t, b, v, last));
}

/* Merton (1976), condition on the Poisson jump count. Start at the mode
 * so the first weight does not underflow for large intensities. */
static Value jump(Call *c) {
  int q = side(c->args[0], 0);
  double s = number_at(c, 1), k = number_at(c, 2), t = number_at(c, 3),
         r = number_at(c, 4), v = number_at(c, 5), m = number_at(c, 6) * t,
         g = number_at(c, 7);
  if (!q || t < 0 || m < 0 || g < 0 || g > 1 || v < 0 || m > 1e8) {
    return bad_number();
  }
  if (!m || !g) {
    return price(european(q, s, k, t, r, v, r));
  }
  int mode = (int)m;
  double total = 0, weights = 0;
  for (int step = -1; step <= 1; step += 2) {
    double weight = 1;
    for (int n = mode;; n += step) {
      if (step < 0 || n != mode) {
        total += weight * european(q, s, k, t, r, v * sqrt(1 - g + g * n / m), r);
        weights += weight;
      }
      weight *= step < 0 ? n / m : m / (n + 1);
      if (weight < 1e-18) {
        break;
      }
    }
  }
  return price(total / weights);
}

/* Pechtl (1995), sum the discounted expected digital payments. */
static Value time_switch(Call *c) {
  int q = side(c->args[0], 0);
  double s = number_at(c, 1), k = number_at(c, 2), a = number_at(c, 3),
         t = number_at(c, 4), m = number_at(c, 5), dt = number_at(c, 6),
         r = number_at(c, 7), b = number_at(c, 8), v = number_at(c, 9);
  if (!q || s <= 0 || k <= 0 || t < 0 || m < 0 || dt <= 0 || v < 0 ||
      t / dt > 1000000) {
    return bad_number();
  }
  for (int i = 1; i <= t / dt; i++) {
    double u = i * dt, x = q * (log(s / k) + (b - v * v / 2) * u);
    m += v ? normal(x / (v * sqrt(u))) : x > 0;
  }
  return price(a * dt * exp(-r * t) * m);
}

/* Cox, Ross and Rubinstein (1979). Roll a single level back in place. */
static Value option_tree(Call *c) {
  char style = c->args[0].length ? c->args[0].as.text[0] : 0;
  bool early = style == 'a' || style == 'A';
  int q = side(c->args[1], 0);
  double steps = floor(number_at(c, 2)), s = number_at(c, 3), k = number_at(c, 4),
         t = number_at(c, 5), r = number_at(c, 6), v = number_at(c, 7),
         b = number_or(c, 8, 0);
  if ((!early && style != 'e' && style != 'E') || !q || steps < 1 || steps > 10000 ||
      s < 0 || k < 0 || t < 0 || v < 0) {
    return bad_number();
  }
  int n = (int)steps;
  double dt = t / n, h = v * sqrt(dt), df = exp(-r * dt);
  if (!h) {
    double p = european(q, s, k, t, r, 0, b);
    if (early) {
      for (int i = 0; i < n; i++) {
        p = fmax(p, european(q, s, k, i * dt, r, 0, b));
      }
    }
    return price(p);
  }
  double up = expm1(b * dt + h) / expm1(2 * h);
  if (up < 0 || up > 1) {
    return bad_number();
  }
  double *p = formula_allocate(c->context->arena, (n + 1) * sizeof(double));
  if (!p) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  for (int i = n; i >= 0; i--) {
    for (int j = 0; j <= i; j++) {
      double hold = i == n ? 0 : df * ((1 - up) * p[j] + up * p[j + 1]);
      p[j] = early || i == n ? fmax(hold, q * (s * exp((2 * j - i) * h) - k)) : hold;
    }
  }
  return price(p[0]);
}

/* Barone-Adesi and Whaley (1987). Solve value matching after eliminating
 * the coefficient of the power term by smooth pasting. */
static double baw(int q, double s, double k, double t, double r, double v, double b) {
  if ((q == 1 && b >= r) || (q == -1 && r == 0 && b <= 0)) {
    return european(q, s, k, t, r, v, b);
  }
  double w = v * sqrt(t), a = .5 - b / (v * v), carry = exp((b - r) * t);
  double beta = a + q * sqrt(a * a + 2 * (r ? r / -expm1(-r * t) : 1 / t) / (v * v));
  double lo = 0, hi = k;
  if (q > 0) {
    /* Bound the call boundary by its perpetual counterpart. */
    double perpetual = a + sqrt(a * a + 2 * r / (v * v));
    hi = k * perpetual / (perpetual - 1);
  }
  for (int i = 0; i < 80; i++) {
    double x = (lo + hi) / 2, d = (log(x / k) + b * t) / w + w / 2;
    double premium = q * x * (1 - carry * normal(q * d)) / beta;
    double gap = q * (x - k) - european(q, x, k, t, r, v, b) - premium;
    if (q * gap < 0) {
      lo = x;
    } else {
      hi = x;
    }
  }
  double x = (lo + hi) / 2, d = (log(x / k) + b * t) / w + w / 2;
  if (q * (s - x) >= 0) {
    return q * (s - k);
  }
  return european(q, s, k, t, r, v, b) +
         q * x * (1 - carry * normal(q * d)) / beta * pow(s / x, beta);
}

/* Bjerksund and Stensland (1993), reflected lognormal moment below H
 * with absorbing boundary I. */
static double phi(double s, double t, double r, double b, double v, double g, double h,
                  double i) {
  double w = v * sqrt(t), z = log(i / s),
         d = (log(h / s) - (b + (g - .5) * v * v) * t) / w;
  return exp((-r + g * b + g * (g - 1) * v * v / 2) * t + g * log(s)) *
         (normal(d) - exp((2 * b / (v * v) + 2 * g - 1) * z) * normal(d - 2 * z / w));
}

static double american(double s, double k, double t, double r, double v, double b) {
  if (b >= r) {
    return european(1, s, k, t, r, v, b);
  }
  double a = .5 - b / (v * v), beta = a + sqrt(a * a + 2 * r / (v * v));
  double inf = k * beta / (beta - 1), base = fmax(k, k * r / (r - b));
  double i =
      base - (inf - base) * expm1(-(b * t + 2 * v * sqrt(t)) * base / (inf - base));
  if (s >= i) {
    return s - k;
  }
  double alpha = (i - k) * pow(i, -beta);
  return alpha * (pow(s, beta) - phi(s, t, r, b, v, beta, i, i)) +
         phi(s, t, r, b, v, 1, i, i) - phi(s, t, r, b, v, 1, k, i) -
         k * (phi(s, t, r, b, v, 0, i, i) - phi(s, t, r, b, v, 0, k, i));
}

/* With deterministic prices maximize discounted intrinsic value at the
 * endpoints and the sole possible stationary point. */
static double deterministic(int q, double s, double k, double t, double r, double b) {
  double best = fmax(q * (s - k), european(q, s, k, t, r, 0, b));
  if (b && r && r != b && r / (r - b) > 0) {
    double u = log((k / s) * (r / (r - b))) / b;
    if (u > 0 && u < t) {
      best = fmax(best, european(q, s, k, u, r, 0, b));
    }
  }
  return best;
}

static Value early_exercise(Call *c) {
  int q = side(c->args[0], 0);
  double s = number_at(c, 1), k = number_at(c, 2), t = number_at(c, 3),
         r = number_at(c, 4), v = number_at(c, 5), b = number_at(c, 6);
  if (!q || s <= 0 || k <= 0 || t < 0 || v < 0) {
    return bad_number();
  }
  if (!t || !v) {
    return price(deterministic(q, s, k, t, r, b));
  }
  if (!strcmp(c->function->name, "OPT_BAW_AMER")) {
    return price(baw(q, s, k, t, r, v, b));
  }
  return price(q > 0 ? american(s, k, t, r, v, b) : american(k, s, t, r - b, v, -b));
}

/* Margrabe (1978) change of numeraire, and Kirk's spread approximation
 * with the second volatility scaled by the futures share of the strike. */
static double relative_vol(double a, double b, double rho) {
  return sqrt((a - b) * (a - b) + 2 * a * b * (1 - rho));
}

static Value exchange(Call *c) {
  double s = number_at(c, 0) * number_at(c, 2), k = number_at(c, 1) * number_at(c, 3),
         t = number_at(c, 4), r = number_at(c, 5), b = number_at(c, 6),
         d = number_at(c, 7), u = number_at(c, 8), v = number_at(c, 9),
         rho = number_at(c, 10);
  if (s <= 0 || k <= 0 || t < 0 || u < 0 || v < 0 || fabs(rho) > 1) {
    return bad_number();
  }
  double vol = relative_vol(u, v, rho);
  if (c->function->name[4] == 'A' && t) {
    if (!vol) {
      return price(deterministic(1, s, k, t, r - d, b - d));
    }
    return price(american(s, k, t, r - d, vol, b - d));
  }
  return price(european(1, s, k, t, r - d, vol, b - d));
}

static Value spread(Call *c) {
  int q = side(c->args[0], 0);
  double s = number_at(c, 1), f = number_at(c, 2), k = f + number_at(c, 3),
         t = number_at(c, 4), r = number_at(c, 5), u = number_at(c, 6),
         v = number_at(c, 7), rho = number_at(c, 8);
  if (k <= 0 || f < 0 || t < 0 || u < 0 || v < 0 || fabs(rho) > 1) {
    return bad_number();
  }
  return price(european(q, s, k, t, r, relative_vol(u, v * f / k, rho), 0));
}

/* Goldman, Sosin and Gatto (1979), floating lookback. A fixed call is
 * a floating put with its running maximum floored at K, plus S_T-K.
 * Differentiate the reflection term at zero carry to remove its pole. */
static Value lookback(Call *c) {
  bool fixed = c->count == 9;
  int q = side(c->args[0], 0) * (fixed ? -1 : 1);
  double s = number_at(c, 1), low = number_at(c, 2), high = number_at(c, 3),
         k = fixed ? number_at(c, 4) : 0, t = number_at(c, 4 + fixed),
         r = number_at(c, 5 + fixed), b = number_at(c, 6 + fixed),
         v = number_at(c, 7 + fixed);
  if (!q || low <= 0 || low > s || high < s || k < 0 || t < 0 || v <= 0) {
    return bad_number();
  }
  double h = q > 0 ? (fixed ? fmin(low, k) : low) : fmax(high, k);
  double f = s * exp(b * t), df = exp(-r * t), p = q * (f - h);
  if (t && h) {
    double w = v * sqrt(t), x = log(s / h), d = x / w + w / 2, z = b * t / w;
    double extra = fabs(z) < 1e-12
                       ? s * w * (density(d) - q * d * normal(-q * d))
                       : -q * s * v * v / (2 * b) *
                             (exp(b * t) * normal(-q * (d + z)) -
                              exp(-2 * b * x / (v * v)) * normal(-q * (d - z)));
    p = black(q, f, h, w) + extra;
  }
  return price(df * (p - (fixed ? q * (f - k) : 0)));
}

/* Positive half of the 16-point Gauss-Legendre rule (roots of P16 and
 * weights 2/((1-x^2)P16'(x)^2), Abramowitz and Stegun 25.4). */
static const double nodes[] = {.09501250983763744, .2816035507792589, .4580167776572274,
                               .6178762444026438,  .755404408355003,  .8656312023878317,
                               .9445750230732326,  .9894009349916499};
static const double weights[] = {
    .1894506104550685,  .1826034150449236,  .16915651939500254, .14959598881657673,
    .12462897125553387, .09515851168249278, .06225352393864789, .027152459411754095};

/* Plackett (1954): integrate the bivariate normal density with respect
 * to correlation, substituting rho=sin(angle) to cancel the singularity. */
static double joint(double x, double y, double rho) {
  if (rho == 1) {
    return normal(fmin(x, y));
  }
  if (rho == -1) {
    return fmax(0, normal(x) - normal(-y));
  }
  double a = 0, end = asin(rho), sum = 0;
  while (a != end) {
    double step =
        copysign(fmin(fabs(end - a), .5 * (1.5707963267948966 - fabs(a))), end);
    double mid = a + step / 2;
    for (int j = -8; j < 8; j++) {
      int i = j < 0 ? -j - 1 : j;
      double theta = mid + copysign(nodes[i], j) * step / 2;
      double z = (x - y * sin(theta)) / cos(theta);
      sum += step / 2 * weights[i] * exp(-.5 * (z * z + y * y));
    }
    a += step;
  }
  return normal(x) * normal(y) + sum / 6.283185307179586;
}

/* Two-asset correlation payoff (Haug). The gate is open when the first
 * standard normal exceeds -gate. Asset weighting shifts both cutoffs. */
static double gated(int q, double f, double k, double w, double gate, double rho) {
  double d = log(f / k) / w - w / 2;
  return q * (f * joint(gate + rho * w, q * (d + w), q * rho) -
              k * joint(gate, q * d, q * rho));
}

static Value correlation(Call *c) {
  int q = side(c->args[0], 0);
  double s = number_at(c, 1), f = number_at(c, 2), h = number_at(c, 3),
         k = number_at(c, 4), t = number_at(c, 5), a = number_at(c, 6),
         b = number_at(c, 7), r = number_at(c, 8), u = number_at(c, 9),
         v = number_at(c, 10), rho = number_at(c, 11);
  if (!q || s <= 0 || f <= 0 || h <= 0 || k <= 0 || t < 0 || u < 0 || v < 0 ||
      fabs(rho) > 1) {
    return bad_number();
  }
  double x = log(s / h) + (a - u * u / 2) * t;
  if (!t || !u) {
    return price(q * x > 0 ? european(q, f, k, t, r, v, b) : 0);
  }
  double gate = q * x / (u * sqrt(t));
  if (!v) {
    return price(normal(gate) * european(q, f, k, t, r, v, b));
  }
  return price(exp(-r * t) * gated(q, f * exp(b * t), k, v * sqrt(t), gate, q * rho));
}

/* Geske compound options, Rubinstein chooser, Longstaff writer-extendible
 * and Roll-Geske-Whaley dividend call (Haug). At the first date each
 * payoff selects one of two contracts. Bisect the crossing in standard
 * normal coordinates, then integrate both sides as truncated options. */
static Value decision(Call *c) {
  const char *name = c->function->name + 4;
  bool rgw = *name == 'R', chooser = *name == 'C', extend = *name == 'E';
  int q = rgw || chooser ? 1 : side(c->args[0], 0);
  int inner = q;
  if (!rgw && !chooser && !extend) {
    inner = side(c->args[0], 1);
  }
  int first_time = rgw ? 2 : (chooser ? 3 : 4);
  double s = number_at(c, rgw || chooser ? 0 : 1);
  double h = number_at(c, rgw ? 1 : 2), k = number_at(c, rgw || chooser ? 1 : 3);
  double t = number_at(c, first_time), u = number_at(c, first_time + 1);
  double p = chooser ? number_at(c, 5) : u;
  double r = number_at(c, rgw ? 4 : 6), b = rgw ? r : number_at(c, 7),
         v = number_at(c, rgw ? 6 : 8), div = rgw ? number_at(c, 5) : 0;
  s -= div * exp(-r * t);
  if (!q || !inner || s <= 0 || h <= 0 || k <= 0 || t <= 0 || u <= t || p <= t ||
      v <= 0 || div < 0) {
    return bad_number();
  }
  double f = s * exp(b * t), w = v * sqrt(t), df = exp(-r * t);
  int sign = extend ? -q : (rgw ? -1 : q * inner);
  double gate = sign * (log(f / h) / w - w / 2);
  if (!extend) {
    double lo = -12, hi = 12;
    for (int i = 0; i < 60; i++) {
      double z = (lo + hi) / 2, x = f * exp(w * (z - w / 2));
      double left = european(inner, x, k, u - t, r, v, b);
      double right = h;
      if (chooser) {
        right = european(-1, x, h, p - t, r, v, b);
      }
      if (rgw) {
        right = x + div - k;
      }
      if (rgw ? right < left : inner * (left - right) < 0) {
        lo = z;
      } else {
        hi = z;
      }
    }
    gate = -sign * (lo + hi) / 2;
  }
  double selected = exp(-r * u) * gated(inner, s * exp(b * u), k, v * sqrt(u), gate,
                                        sign * sqrt(t / u));
  if (chooser) {
    return price(selected + exp(-r * p) * gated(-1, s * exp(b * p), h, v * sqrt(p),
                                                -gate, -sqrt(t / p)));
  }
  if (extend) {
    return price(selected + european(q, s, h, t, r, v, b));
  }
  if (rgw) {
    return price(selected + df * (f * normal(w - gate) + (div - k) * normal(-gate)));
  }
  return price(q * (selected - h * df * normal(gate)));
}

/* Put-call parity at the choice date reduces a simple chooser to a call
 * plus a put with the same forward and shorter variance horizon. */
static Value simple(Call *c) {
  double s = number_at(c, 0), k = number_at(c, 1), t = number_at(c, 2),
         u = number_at(c, 3), r = number_at(c, 4), b = number_at(c, 5),
         v = number_at(c, 6);
  if (t < 0 || u < t || v < 0) {
    return bad_number();
  }
  return price(european(1, s, k, u, r, v, b) +
               exp(-r * u) * black(-1, s * exp(b * u), k, v * sqrt(t)));
}

/* Miltersen and Schwartz (1998), commodity futures under stochastic rates
 * and convenience yields. Integrate squared futures diffusion and its
 * covariance with the option-maturity bond under the forward measure. */
static double duration_factor(double k, double t) {
  return k ? -expm1(-k * t) / k : t;
}

static Value commodity(Call *c) {
  int q = side(c->args[0], 0);
  double df = number_at(c, 1), f = number_at(c, 2), k = number_at(c, 3),
         t = number_at(c, 4), u = number_at(c, 5), s = number_at(c, 6),
         e = number_at(c, 7), v = number_at(c, 8), se = number_at(c, 9),
         sf = number_at(c, 10), ef = number_at(c, 11), ke = number_at(c, 12),
         kf = number_at(c, 13);
  if (!q || df <= 0 || t < 0 || u < t || s < 0 || e < 0 || v < 0 || fabs(se) > 1 ||
      fabs(sf) > 1 || fabs(ef) > 1 ||
      1 + 2 * se * sf * ef - se * se - sf * sf - ef * ef < -1e-14 || ke < 0 || kf < 0) {
    return bad_number();
  }
  double variance = 0, cov = 0;
  for (int j = -8; j < 8; j++) {
    int i = j < 0 ? -j - 1 : j;
    double x = t / 2 * (1 + copysign(nodes[i], j)), weight = t / 2 * weights[i];
    double y = -e * duration_factor(ke, u - x), z = v * duration_factor(kf, u - x);
    variance +=
        weight * (s * s + y * y + z * z + 2 * (se * s * y + sf * s * z + ef * y * z));
    cov -= weight * v * duration_factor(kf, t - x) * (sf * s + ef * y + z);
  }
  return price(df * black(q, f * exp(cov), k, sqrt(variance)));
}

const FormulaFunction formula_options_functions[] = {
    {"OPT_2_ASSET_CORRELATION", "snnnnnnnnnnn", correlation, NULL, false},
    {"OPT_AMER_EXCHANGE", "nnnnnnnnnnn", exchange, NULL, false},
    {"OPT_BAW_AMER", "snnnnnn", early_exercise, NULL, false},
    {"OPT_BINOMIAL", "ssnnnnnn|n", option_tree, NULL, false},
    {"OPT_BJER_STENS", "snnnnnn", early_exercise, NULL, false},
    {"OPT_BS", "snnnnn|n", bs, NULL, false},
    {"OPT_BS_CARRYCOST", "snnnnn|n", bs, NULL, false},
    {"OPT_BS_DELTA", "snnnnn|n", bs, NULL, false},
    {"OPT_BS_GAMMA", "nnnnn|n", bs, NULL, false},
    {"OPT_BS_RHO", "snnnnn|n", bs, NULL, false},
    {"OPT_BS_THETA", "snnnnn|n", bs, NULL, false},
    {"OPT_BS_VEGA", "nnnnn|n", bs, NULL, false},
    {"OPT_COMPLEX_CHOOSER", "nnnnnnnnn", decision, NULL, false},
    {"OPT_EURO_EXCHANGE", "nnnnnnnnnnn", exchange, NULL, false},
    {"OPT_EXEC", "snnnnnnn", variants, NULL, false},
    {"OPT_EXTENDIBLE_WRITER", "snnnnnnnn", decision, NULL, false},
    {"OPT_FIXED_STRK_LKBK", "snnnnnnnn", lookback, NULL, false},
    {"OPT_FLOAT_STRK_LKBK", "snnnnnnn", lookback, NULL, false},
    {"OPT_FORWARD_START", "snnnnnnn", variants, NULL, false},
    {"OPT_FRENCH", "snnnnnnn", variants, NULL, false},
    {"OPT_GARMAN_KOHLHAGEN", "snnnnnn", variants, NULL, false},
    {"OPT_JUMP_DIFF", "snnnnnnn", jump, NULL, false},
    {"OPT_MILTERSEN_SCHWARTZ", "snnnnnnnnnnnnn", commodity, NULL, false},
    {"OPT_ON_OPTIONS", "snnnnnnnn", decision, NULL, false},
    {"OPT_RGW", "nnnnnnn", decision, NULL, false},
    {"OPT_SIMPLE_CHOOSER", "nnnnnnn", simple, NULL, false},
    {"OPT_SPREAD_APPROX", "snnnnnnnn", spread, NULL, false},
    {"OPT_TIME_SWITCH", "snnnnnnnnn", time_switch, NULL, false},
    {NULL, NULL, NULL, NULL, false}};
