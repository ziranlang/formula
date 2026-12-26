#include "functions.h"

/* Stephens, Tests Based on EDF Statistics (1986), Table 4.9. The sheet reports
 * the corrected Anderson-Darling statistic but the unadjusted Cramer-von
 * Mises statistic. Both significance calculations use the correction. */
static double anderson_p(double z) {
  if (z < .2) {
    return -expm1(-13.436 + z * (101.14 - 223.73 * z));
  }
  if (z < .34) {
    return -expm1(-8.318 + z * (42.796 - 59.938 * z));
  }
  if (z < .6) {
    return exp(.9177 - z * (4.279 + 1.38 * z));
  }
  /* Do not extrapolate past the minimum of the fitted tail. */
  return z >= 5.709 / .0372 ? 0 : exp(1.2937 - z * (5.709 - .0186 * z));
}

static double cramer_p(double w, double n) {
  double z = w * (1 + .5 / n);
  if (z < .0275) {
    return -expm1(-13.953 + z * (775.5 - 12542.61 * z));
  }
  if (z < .051) {
    return -expm1(-5.903 + z * (179.546 - 1515.29 * z));
  }
  if (z < .092) {
    return exp(.886 - z * (31.62 + 10.897 * z));
  }
  return z >= 1.1 ? 0 : exp(1.111 - z * (34.242 - 12.832 * z));
}

/* Dallal and Wilkinson (1986), analytic approximation for the Lilliefors
 * test. Above 10%, use the empirical quartics for Stephens' modified D
 * (normality test conventions described in the nortest user manual). */
static double lilliefors_p(double d, double n) {
  /* Dallal-Wilkinson rescale D to a sample of 100 for larger n. */
  double m = fmin(n, 100), x = d * pow(n / m, .49), y = x * sqrt(m + 2.78019);
  double p =
      exp(y * (2.99587 - 7.01256 * y) - .122119 + .974598 / sqrt(m) + 1.67997 / m);
  if (p <= .1) {
    return p;
  }
  double z = d * (sqrt(n) - .01 + .85 / sqrt(n));
  if (z <= .302) {
    return 1;
  }
  if (z <= .5) {
    return 2.76773 +
           z * (-19.828315 + z * (80.709644 + z * (-138.55152 + 81.218052 * z)));
  }
  if (z <= .9) {
    return -4.901232 +
           z * (40.662806 + z * (-97.490286 + z * (94.029866 - 32.355711 * z)));
  }
  return 6.198765 +
         z * (-19.558097 + z * (23.186922 + z * (-12.234627 + 2.423045 * z)));
}

/* Blom (1958) normal scores. Only the lower half is needed. Invert the
 * standard normal tail by bisection (n <= 5000 puts every score below 4). */
static double score(int i, int n) {
  double target = (i + .625) / (n + .25), lo = 0, hi = 4;
  for (int j = 0; j < 56; j++) {
    double x = (lo + hi) / 2;
    if (.5 * erfc(x / sqrt(2)) > target) {
      lo = x;
    } else {
      hi = x;
    }
  }
  return (lo + hi) / 2;
}

/* Shapiro and Francia (1972), squared correlation of the ordered data
 * with the normal scores. Pair opposite ranks to cancel the mean. */
static double francia(const double *x, int n, double ss) {
  double cross = 0, norm = 0;
  for (int i = 0; i < n / 2; i++) {
    double z = score(i, n);
    cross += z * (x[n - 1 - i] - x[i]);
    norm += 2 * z * z;
  }
  return fmin(1, cross * cross / (ss * norm));
}

/* Royston (1993), A pocket-calculator algorithm for the Shapiro-Francia
 * test for non-normality. */
static double francia_p(double w, double n) {
  double u = log(n), v = log(u);
  double mean = -1.2725 + 1.0521 * (v - u), sd = 1.0308 - .26758 * (v + 2 / u);
  return w == 1 ? 1 : .5 * erfc((log1p(-w) - mean) / (sqrt(2) * sd));
}

/* For the Anderson-Darling tail beyond erfc's range, use the normal
 * Mills ratio continued fraction (DLMF 7.9.1). */
static double log_cdf(double z) {
  if (z >= -30) {
    return log(.5 * erfc(-z / sqrt(2)));
  }
  double r = 0;
  for (int j = 8; j > 0; j--) {
    r = j / (r - z);
  }
  return -.5 * z * z - .91893853320467274 - log(r - z);
}

/* Gnumeric user manual, ADTEST, CVMTEST, LKSTEST and SFTEST. Retain the
 * third row even for samples outside the permitted size range. */
static Value normality(Call *call) {
  Numbers data = numbers_from(call, 0, 1, false);
  if (data.error) {
    return value_error(data.error);
  }
  int n = data.count;
  char test = call->function->name[0];
  Matrix *out = formula_matrix(call->context->arena, 3, 1);
  if (!out) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  out->values[2] = value_number(n);
  out->values[0] = out->values[1] = bad_value();
  if (n < (test == 'A' || test == 'C' ? 8 : 5) || (test == 'S' && n > 5000)) {
    return value_matrix(out);
  }
  double *x = data.items;
  sort_numbers(x, n);
  double p, stat;
  if (x[0] == x[n - 1]) {
    /* A point mass has a unit CDF jump. Correlation and log tails
     * are undefined for this sample. */
    if (test == 'S') {
      return value_matrix(out);
    }
    if (test == 'A') {
      out->values[0] = out->values[1] = bad_number();
      return value_matrix(out);
    }
    stat = test == 'C' ? n / 3. : 1;
    p = test == 'C' ? cramer_p(stat, n) : lilliefors_p(stat, n);
  } else {
    /* Location and scale are immaterial. Keep the sum of squares bounded
     * even when the original observations are near the floating limit. */
    int power;
    frexp(fmax(fabs(x[0]), fabs(x[n - 1])), &power);
    double origin = ldexp(x[n / 2], -power);
    for (int i = 0; i < n; i++) {
      x[i] = ldexp(x[i], -power) - origin;
    }
    double mean = mean_of(x, n), ss = squares_around(x, n, mean),
           sd = sqrt(ss / (n - 1));
    if (test == 'S') {
      stat = francia(x, n, ss);
      p = francia_p(stat, n);
    } else {
      /* Anderson-Darling, Cramer-von Mises and Lilliefors statistics
       * for a normal distribution with estimated mean and variance. */
      double distance = 0;
      for (int i = 0; i < n; i++) {
        double z = (x[i] - mean) / sd;
        if (test == 'A') {
          x[i] = n + (2. * i + 1) * log_cdf(z) + (2. * (n - i) - 1) * log_cdf(-z);
        } else {
          double delta = .5 * erfc(-z / sqrt(2)) - (i + .5) / n;
          x[i] = delta * delta;
          distance = fmax(distance, fabs(delta) + .5 / n);
        }
      }
      if (test == 'A') {
        stat = -sum_of(x, n) / n * (1 + (.75 + 2.25 / n) / n);
        p = anderson_p(stat);
      } else if (test == 'C') {
        stat = 1 / (12. * n) + sum_of(x, n);
        p = cramer_p(stat, n);
      } else {
        stat = distance;
        p = lilliefors_p(stat, n);
      }
    }
  }
  out->values[0] = formula_check(value_number(p));
  out->values[1] = formula_check(value_number(stat));
  return value_matrix(out);
}

/* Cronbach (1951), coefficient alpha. The common sample variance divisor
 * cancels. Center each item before adding the scores for each subject. */
static Value cronbach(Call *call) {
  int k = call->count;
  if (k < 2) {
    return bad_value();
  }
  Numbers total = {0};
  double within = 0;
  for (int j = 0; j < k; j++) {
    Numbers item = numbers_from(call, j, j + 1, false);
    if (item.error) {
      return value_error(item.error);
    }
    if (j && item.count != total.count) {
      return bad_value();
    }
    if (!item.count) {
      return bad_value();
    }
    double mean = mean_of(item.items, item.count);
    within += squares_around(item.items, item.count, mean);
    if (!j) {
      total = item;
    }
    for (int i = 0; i < item.count; i++) {
      double centered = item.items[i] - mean;
      total.items[i] = j ? total.items[i] + centered : centered;
    }
  }
  double ss =
      squares_around(total.items, total.count, mean_of(total.items, total.count));
  return ss > 0 ? formula_check(value_number((double)k / (k - 1) * (1 - within / ss)))
                : bad_number();
}

/* Gnumeric SSMEDIAN, grouped median L + width * (N/2 - CF)/F.
 * Center the interval on the ordinary median, including an even split. */
static Value ssmedian(Call *call) {
  Numbers x = numbers_from(call, 0, 1, false);
  if (x.error) {
    return value_error(x.error);
  }
  double width = number_or(call, 1, 1);
  int n = x.count;
  if (!n || width <= 0) {
    return bad_number();
  }
  sort_numbers(x.items, n);
  double middle = x.items[n / 2];
  if (n % 2 == 0 && middle != x.items[n / 2 - 1]) {
    return value_number(middle / 2 + x.items[n / 2 - 1] / 2);
  }
  int lower = 0, upper = n;
  while (lower < n && x.items[lower] < middle - width / 2) {
    lower++;
  }
  while (upper > lower && x.items[upper - 1] > middle + width / 2) {
    upper--;
  }
  return value_number(middle + width * ((n * .5 - lower) / (upper - lower) - .5));
}

/* OpenFormula 1.3 Part 4, PROB. Collect the two numeric sequences
 * independently before matching their entries in order. */
static Value prob(Call *call) {
  Numbers x = numbers_from(call, 0, 1, false), p = numbers_from(call, 1, 2, false);
  if (x.error || p.error) {
    return value_error(x.error ? x.error : p.error);
  }
  if (x.count != p.count) {
    return value_error(FORMULA_ERROR_MISSING);
  }
  double lo = number_at(call, 2), hi = number_or(call, 3, lo);
  if (fabs(sum_of(p.items, p.count) - 1) > 1e-15) {
    return bad_number();
  }
  int used = 0;
  for (int i = 0; i < p.count; i++) {
    if (p.items[i] <= 0 || p.items[i] > 1) {
      return bad_number();
    }
    if (x.items[i] >= lo && x.items[i] <= hi) {
      p.items[used++] = p.items[i];
    }
  }
  return value_number(sum_of(p.items, used));
}

const FormulaFunction formula_normality_functions[] = {
    {"ADTEST", "r", normality, NULL, false},
    {"CVMTEST", "r", normality, NULL, false},
    {"LKSTEST", "r", normality, NULL, false},
    {"SFTEST", "r", normality, NULL, false},
    {"CRONBACH", "r*r", cronbach, NULL, false},
    {"SSMEDIAN", "r|n", ssmedian, NULL, false},
    {"PROB", "rrn|n", prob, NULL, false},
    {NULL, NULL, NULL, NULL, false}};
