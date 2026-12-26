#include "functions.h"

#include <complex.h>

/* Array shapes and options follow the published Gnumeric time series
 * function reference. Numeric sequences omit text, logicals and blanks. */
static int sequence(Call *call, Numbers *data) {
  View v;
  int error = view_of(call->context, call->args[0], &v);
  if (error) {
    return error;
  }
  if (v.rows != 1 && v.columns != 1) {
    return FORMULA_ERROR_VALUE;
  }
  *data = numbers_from(call, 0, 1, false);
  return data->error;
}

static Value finite_sample(double x) {
  return isfinite(x) ? value_number(x) : bad_number();
}

/* Hodrick and Prescott (1997), penalized second differences. With D the
 * second-difference operator, solve (I + lambda D D') z = lambda D y.
 * The cycle is D'z. This form preserves linear inputs exactly. Store only
 * the diagonal and first multiplier of a banded LDL' factorization. */
static Value run_hpfilter(Call *call) {
  Numbers data;
  int error = sequence(call, &data);
  if (error) {
    return value_error(error);
  }
  int n = data.count, m = n - 2;
  if (n < 6 || n > FORMULA_MATRIX_LIMIT / 2) {
    return bad_value();
  }
  FormulaArena *arena = call->context->arena;
  Matrix *out = formula_matrix(arena, n, 2);
  double *d = formula_allocate(arena, sizeof *d * m);
  double *l = formula_allocate(arena, sizeof *l * m);
  double *z = formula_allocate(arena, sizeof *z * m);
  if (!out || !d || !l || !z) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  double lambda = number_or(call, 1, 1600), *y = data.items;
  double scale = fmax(1, fabs(lambda)), w = lambda / scale;
  for (int i = 0; i < m; i++) {
    l[i] = 0;
    d[i] = 1 / scale + 6 * w;
    z[i] = w * ((y[i + 2] - y[i + 1]) - (y[i + 1] - y[i]));
    if (i >= 2) {
      d[i] -= w * w / d[i - 2];
      z[i] -= w / d[i - 2] * z[i - 2];
    }
    if (i >= 1) {
      l[i] = (-4 * w - w * l[i - 1]) / d[i - 1];
      d[i] -= l[i] * l[i] * d[i - 1];
      z[i] -= l[i] * z[i - 1];
    }
    if (d[i] == 0) {
      return value_error(FORMULA_ERROR_DIVIDE);
    }
  }
  for (int i = m - 1; i >= 0; i--) {
    z[i] /= d[i];
    if (i + 1 < m) {
      z[i] -= l[i + 1] * z[i + 1];
    }
    if (i + 2 < m) {
      z[i] -= w / d[i] * z[i + 2];
    }
  }
  for (int i = 0; i < n; i++) {
    double cycle = (i < m ? z[i] : 0) - (i > 0 && i <= m ? 2 * z[i - 1] : 0)
                   + (i >= 2 ? z[i - 2] : 0);
    out->values[2 * i] = finite_sample(y[i] - cycle);
    out->values[2 * i + 1] = finite_sample(cycle);
  }
  return value_matrix(out);
}

typedef struct {
  double x, y, b, c, d;
} Knot;

typedef struct {
  Knot *points;
  int count, method;
} Curve;

static int by_x(const void *left, const void *right) {
  const Knot *a = left, *b = right;
  return (a->x > b->x) - (a->x < b->x);
}

/* Natural cubic spline, Burden & Faires, Numerical Analysis, section 3.5.
 * Solve the tridiagonal continuity equations for the quadratic coefficients
 * with zero endpoint curvature. Store each polynomial relative to its knot. */
static int make_curve(Call *call, int xarg, int yarg, int method, Curve *curve) {
  Numbers x, y;
  int error = number_pairs(call, xarg, yarg, FORMULA_ERROR_VALUE, &x, &y);
  if (error) {
    return error;
  }
  int n = x.count;
  if (method < 0 || method > 5 || n < (method >= 4 ? 3 : 2)) {
    return FORMULA_ERROR_VALUE;
  }
  Knot *p = formula_allocate(call->context->arena, n * sizeof *p);
  if (!p) {
    return FORMULA_ERROR_MEMORY;
  }
  bool sorted = true;
  for (int i = 0; i < n; i++) {
    p[i] = (Knot){x.items[i], y.items[i], 0, 0, 0};
    if (i && p[i].x < p[i - 1].x) {
      sorted = false;
    }
  }
  if (!sorted) {
    qsort(p, n, sizeof *p, by_x);
  }
  for (int i = 0; i < n - 1; i++) {
    double h = p[i + 1].x - p[i].x;
    if (!(h > 0) || !isfinite(h)) {
      return FORMULA_ERROR_VALUE;
    }
    if (method / 2 != 1) {
      p[i].b = (p[i + 1].y - p[i].y) / h;
    }
    if (method >= 4 && i > 0) {
      double prev = p[i].x - p[i - 1].x;
      double pivot = 2 * (prev + h) - prev * p[i - 1].d;
      p[i].d = h / pivot;
      p[i].c = (3 * (p[i].b - p[i - 1].b) - prev * p[i - 1].c) / pivot;
    }
  }
  if (method >= 4) {
    for (int i = n - 2; i >= 0; i--) {
      double h = p[i + 1].x - p[i].x;
      p[i].c -= p[i].d * p[i + 1].c;
      p[i].b -= h * (2 * p[i].c + p[i + 1].c) / 3;
      p[i].d = (p[i + 1].c - p[i].c) / (3 * h);
    }
  }
  *curve = (Curve){p, n, method};
  return 0;
}

static int segment(const Curve *curve, double x) {
  int low = 0, high = curve->count;
  while (low + 1 < high) {
    int mid = (low + high) / 2;
    if (curve->points[mid].x <= x) {
      low = mid;
    } else {
      high = mid;
    }
  }
  if (low == curve->count - 1 && curve->method / 2 != 1) {
    low--;
  }
  return low;
}

static double polynomial(const Knot *p, double x) {
  double t = x - p->x;
  return p->y + t * (p->b + t * (p->c + t * p->d));
}

/* Simpson's rule integrates each cubic exactly. Split only at interior
 * knots, extending the end polynomials beyond the supplied data. */
static double interpolate(const Curve *curve, double x, double end) {
  int i = segment(curve, x);
  const Knot *p = curve->points;
  if (!(curve->method & 1)) {
    return x == p[curve->count - 1].x ? p[curve->count - 1].y : polynomial(p + i, x);
  }
  double total = 0, width = end - x;
  int last = curve->count - (curve->method == 3 ? 1 : 2);
  while (x < end) {
    double next = i < last ? fmin(end, p[i + 1].x) : end;
    double mid = x + (next - x) / 2;
    double mean = polynomial(p + i, x) / 6 + polynomial(p + i, mid) * (2.0 / 3)
                  + polynomial(p + i, next) / 6;
    total += (next - x) / width * mean;
    x = next;
    i++;
  }
  return total;
}

static Value run_interpolation(Call *call) {
  Curve curve;
  int method = choice_or(call, 3, 0);
  int error = make_curve(call, 0, 1, method, &curve);
  View targets;
  if (!error) {
    error = view_of(call->context, call->args[2], &targets);
  }
  if (error) {
    return value_error(error);
  }
  int average = method & 1, n = targets.rows - average;
  if (targets.columns != 1 || n < 1) {
    return bad_value();
  }
  Matrix *out = formula_matrix(call->context->arena, n, 1);
  if (!out) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  for (int i = 0; i < n; i++) {
    Value a = view_item(&targets, i), b = average ? view_item(&targets, i + 1) : a;
    if (is_error(a) || is_error(b)) {
      out->values[i] = is_error(a) ? a : b;
    } else if (a.kind != FORMULA_NUMBER || b.kind != FORMULA_NUMBER ||
               (average && b.as.number <= a.as.number)) {
      out->values[i] = bad_value();
    } else {
      out->values[i] = finite_sample(interpolate(&curve, a.as.number, b.as.number));
    }
  }
  return value_matrix(out);
}

static int padded_length(int count) {
  int n = 1;
  while (n < count && n < FORMULA_MATRIX_LIMIT) {
    n *= 2;
  }
  return n;
}

/* Cooley & Tukey (1965), radix-two decimation in time. Bit reversal
 * precedes the butterflies. Both worksheet directions normalize by N,
 * so halve at each stage to avoid overflow in the unscaled sum. */
static void transform(double complex *z, int n, bool inverse) {
  for (int i = 1, j = 0; i < n; i++) {
    int bit = n / 2;
    while (j & bit) {
      j ^= bit;
      bit /= 2;
    }
    j |= bit;
    if (j > i) {
      double complex tmp = z[j];
      z[j] = z[i];
      z[i] = tmp;
    }
  }
  for (int half = 1; half < n; half *= 2) {
    for (int k = 0; k < half; k++) {
      double angle = (inverse ? 1.0 : -1.0) * k / half;
      double complex root = cos_pi(angle) + I * sin_pi(angle);
      for (int i = k; i < n; i += 2 * half) {
        double complex a = z[i] * 0.5, b = z[i + half] * 0.5 * root;
        z[i] = a + b;
        z[i + half] = a - b;
      }
    }
  }
}

static Value run_fourier(Call *call) {
  Numbers data;
  int error = sequence(call, &data);
  if (error) {
    return value_error(error);
  }
  bool separate = logical_or(call, 2, false);
  int n = padded_length(data.count), columns = separate ? 2 : 1;
  if (data.count > n || n > FORMULA_MATRIX_LIMIT / columns) {
    return bad_value();
  }
  FormulaArena *arena = call->context->arena;
  double complex *z = formula_allocate(arena, n * sizeof *z);
  Matrix *out = formula_matrix(arena, n, columns);
  if (!z || !out) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  for (int i = 0; i < n; i++) {
    z[i] = i < data.count ? data.items[i] : 0;
  }
  transform(z, n, logical_or(call, 1, false));
  const FormulaFunction *fn = formula_function("COMPLEX", 7);
  for (int i = 0; i < n; i++) {
    Value parts[] = {finite_sample(creal(z[i])), finite_sample(cimag(z[i]))};
    if (separate) {
      out->values[2 * i] = parts[0];
      out->values[2 * i + 1] = parts[1];
    } else {
      Call format = {call->context, fn, 2, parts, NULL};
      out->values[i] = is_error(parts[0]) || is_error(parts[1]) ? bad_number()
                                                               : fn->run(&format);
    }
  }
  return value_matrix(out);
}

/* Bartlett, Hann and Welch windows (Harris, On the Use of Windows for
 * Harmonic Analysis with the Discrete Fourier Transform, 1978). The
 * worksheet uses a periodic Hann window and an integer half-width. */
static double window(int filter, int i, int count) {
  double t = (double)i / (count / 2) - 1;
  switch (filter) {
  case 1:
    return 1 - fabs(t);
  case 2:
    return (1 - cos_pi(2.0 * i / count)) / 2;
  case 3:
    return 1 - t * t;
  default:
    return 1;
  }
}

/* The worksheet returns the magnitudes of bins [0,N/2). With explicit
 * abscissae, sample a uniform half-open grid. Odd methods integrate over
 * one grid interval centered on each sample. Zero padding follows windowing. */
static Value run_periodogram(Call *call) {
  int filter = choice_or(call, 1, 0);
  if (filter < 0 || filter > 3) {
    return bad_value();
  }
  bool resample = given(call, 2);
  Curve curve;
  Numbers data;
  int count, error;
  double start = 0, step = 0;
  if (resample) {
    error = make_curve(call, 2, 0, choice_or(call, 3, 0), &curve);
    if (error) {
      return value_error(error);
    }
    double requested = number_or(call, 4, padded_length(curve.count));
    if (!(requested >= curve.count && requested <= FORMULA_MATRIX_LIMIT)) {
      return bad_value();
    }
    count = (int)requested;
    start = curve.points[0].x;
    step = (curve.points[curve.count - 1].x - start) / count;
    if (!(step > 0) || !isfinite(step)) {
      return bad_number();
    }
  } else {
    error = sequence(call, &data);
    if (error) {
      return value_error(error);
    }
    count = data.count;
  }
  int n = padded_length(count);
  if (count < 2 || count > n) {
    return bad_value();
  }
  FormulaArena *arena = call->context->arena;
  double complex *z = formula_allocate(arena, n * sizeof *z);
  Matrix *out = formula_matrix(arena, n / 2, 1);
  if (!z || !out) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  for (int i = 0; i < count; i++) {
    double y;
    if (resample) {
      double x = start + i * step;
      double half = curve.method & 1 ? step / 2 : 0;
      y = interpolate(&curve, x - half, x + half);
    } else {
      y = data.items[i];
    }
    z[i] = window(filter, i, count) * y;
  }
  for (int i = count; i < n; i++) {
    z[i] = 0;
  }
  transform(z, n, false);
  for (int i = 0; i < n / 2; i++) {
    out->values[i] = finite_sample(cabs(z[i]));
  }
  return value_matrix(out);
}

const FormulaFunction formula_signals_functions[] = {
    {"FOURIER", "m|bb", run_fourier, NULL, false},
    {"HPFILTER", "m|n", run_hpfilter, NULL, false},
    {"INTERPOLATION", "mmm|n", run_interpolation, NULL, false},
    {"PERIODOGRAM", "m|nmnn", run_periodogram, NULL, false},
    {NULL, NULL, NULL, NULL, false}};
