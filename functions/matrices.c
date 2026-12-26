#include "functions.h"

#include <float.h>

/* OpenFormula (ODF 1.3 part 4), matrix functions. Keep coordinates intact,
 * including when reading a range with empty cells. */
static Value finite_number(double x) {
  return isfinite(x) ? value_number(x) : bad_number();
}

static int read_numbers(const View *v, bool transpose, double *out) {
  for (int i = 0; i < v->rows; i++) {
    for (int j = 0; j < v->columns; j++) {
      Value item = view_at(v, i, j);
      if (is_error(item)) {
        return item.error;
      }
      if (item.kind != FORMULA_NUMBER) {
        return FORMULA_ERROR_VALUE;
      }
      out[transpose ? j * v->rows + i : i * v->columns + j] = item.as.number;
    }
  }
  return 0;
}

static double *workspace(Call *call, int rows, int columns) {
  if (rows < 1 || columns < 1 || rows > FORMULA_MATRIX_LIMIT / columns) {
    return NULL;
  }
  return formula_allocate(call->context->arena, sizeof(double) * rows * columns);
}

static Matrix *identity(Call *call, int n) {
  Matrix *m = formula_matrix(call->context->arena, n, n);
  if (m) {
    for (int i = 0; i < n; i++) {
      for (int j = 0; j < n; j++) {
        m->values[i * n + j] = value_number(i == j);
      }
    }
  }
  return m;
}

static Value run_munit(Call *call) {
  double n = floor(number_at(call, 0));
  if (!(n >= 1 && n * n <= FORMULA_MATRIX_LIMIT)) {
    return bad_value();
  }
  return value_matrix(identity(call, (int)n));
}

static Value run_mmult(Call *call) {
  View a, b;
  int error = view_of(call->context, call->args[0], &a);
  if (!error) {
    error = view_of(call->context, call->args[1], &b);
  }
  if (error) {
    return value_error(error);
  }
  if (a.columns != b.rows) {
    return bad_value();
  }
  double *left = workspace(call, a.rows, a.columns);
  double *right = workspace(call, b.rows, b.columns);
  Matrix *result = formula_matrix(call->context->arena, a.rows, b.columns);
  if (!left || !right || !result) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  error = read_numbers(&a, false, left);
  if (!error) {
    error = read_numbers(&b, true, right);
  }
  if (error) {
    return value_error(error);
  }
  for (int i = 0; i < a.rows; i++) {
    for (int j = 0; j < b.columns; j++) {
      double sum = 0;
      for (int k = 0; k < a.columns; k++) {
        sum += left[i * a.columns + k] * right[j * b.rows + k];
      }
      result->values[i * b.columns + j] = finite_number(sum);
    }
  }
  return value_matrix(result);
}

/* Gaussian elimination with partial pivoting (Golub & Van Loan, Matrix
 * Computations). For the inverse reduce all rows and apply the same row
 * operations to I. For the determinant only the signed pivots are needed. */
static Value eliminate(Call *call, bool inverse) {
  View v;
  int error = view_of(call->context, call->args[0], &v);
  if (error) {
    return value_error(error);
  }
  int n = v.rows;
  if (n != v.columns || n < 1) {
    return bad_value();
  }
  double *a = workspace(call, n, n);
  Matrix *result = inverse ? identity(call, n) : NULL;
  if (!a || (inverse && !result)) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  error = read_numbers(&v, false, a);
  if (error) {
    return value_error(error);
  }
  double det = 1;
  int exponent = 0;
  for (int k = 0; k < n; k++) {
    int pivot = k;
    for (int i = k + 1; i < n; i++) {
      if (fabs(a[i * n + k]) > fabs(a[pivot * n + k])) {
        pivot = i;
      }
    }
    double d = a[pivot * n + k];
    if (!isfinite(d)) {
      return bad_number();
    }
    if (d == 0) {
      return inverse ? bad_number() : value_number(0);
    }
    if (pivot != k) {
      det = -det;
      for (int j = 0; j < n; j++) {
        double t = a[k * n + j];
        a[k * n + j] = a[pivot * n + j];
        a[pivot * n + j] = t;
        if (inverse) {
          Value swap = result->values[k * n + j];
          result->values[k * n + j] = result->values[pivot * n + j];
          result->values[pivot * n + j] = swap;
        }
      }
    }
    int shift;
    det *= frexp(d, &shift);
    exponent += shift;
    det = frexp(det, &shift);
    exponent += shift;
    if (inverse) {
      for (int j = 0; j < n; j++) {
        result->values[k * n + j].as.number /= d;
        if (j > k) a[k * n + j] /= d;
      }
    }
    for (int i = inverse ? 0 : k + 1; i < n; i++) {
      if (i == k) {
        continue;
      }
      double factor = inverse ? a[i * n + k] : a[i * n + k] / d;
      for (int j = k + 1; j < n; j++) {
        a[i * n + j] -= factor * a[k * n + j];
      }
      if (inverse) {
        for (int j = 0; j < n; j++) {
          result->values[i * n + j].as.number -=
              a[i * n + k] * result->values[k * n + j].as.number;
        }
      }
    }
  }
  if (!inverse) {
    return finite_number(ldexp(det, exponent));
  }
  for (int i = 0; i < n * n; i++) {
    if (!isfinite(result->values[i].as.number)) {
      return bad_number();
    }
  }
  return value_matrix(result);
}

static Value run_minverse(Call *call) {
  return eliminate(call, true);
}

static Value run_mdeterm(Call *call) {
  return eliminate(call, false);
}

/* OpenFormula LINEST, LOGEST, TREND and GROWTH. Store each variable as one
 * contiguous column. The last column is the response, in log space for the
 * exponential model. */
typedef struct {
  int n, p, rank;
  bool constant;
  double *data, *mean, *beta;
  int *active;
} Fit;

/* QR by Givens rotations (Golub & Van Loan, Matrix Computations, ch. 5).
 * Centering removes the intercept from the solve. Compare the remaining
 * length to the original length of each predictor to detect redundancy. */
static void triangularize(Fit *fit) {
  int n = fit->n;
  for (int j = 0; j <= fit->p; j++) {
    double *x = fit->data + j * n;
    fit->mean[j] = 0;
    if (fit->constant) {
      /* Averaging repeated decimals can leave a spurious nonzero column. */
      int i = 1;
      while (i < n && x[i] == x[0]) {
        i++;
      }
      fit->mean[j] = i == n ? x[0] : mean_of(x, n);
    }
    for (int i = 0; i < n; i++) {
      x[i] -= fit->mean[j];
    }
    fit->beta[j] = 0;
  }
  for (int j = 0; j < fit->p && fit->rank < n - fit->constant; j++) {
    double *x = fit->data + j * n;
    int r = fit->rank;
    double scale = 0;
    for (int i = 0; i < n; i++) {
      scale = fmax(scale, fabs(x[i]));
    }
    for (int i = r + 1; i < n; i++) {
      if (x[i] == 0) {
        continue;
      }
      double length = hypot(x[r], x[i]);
      double c = x[r] / length, s = x[i] / length;
      x[r] = length;
      x[i] = 0;
      for (int k = j + 1; k <= fit->p; k++) {
        double *z = fit->data + k * n;
        double top = c * z[r] + s * z[i];
        z[i] = c * z[i] - s * z[r];
        z[r] = top;
      }
    }
    if (fabs(x[r]) > DBL_EPSILON * n * scale) {
      fit->active[fit->rank++] = j;
    }
  }
}

/* Solve R b = rhs on the independent columns. */
static void solve(const Fit *fit, const double *rhs, double *b) {
  for (int i = fit->rank - 1; i >= 0; i--) {
    double t = rhs[i];
    for (int k = i + 1; k < fit->rank; k++) {
      int j = fit->active[k];
      t -= fit->data[j * fit->n + i] * b[j];
    }
    int j = fit->active[i];
    b[j] = t / fit->data[j * fit->n + i];
  }
}

/* OLS covariance = residual variance times R^-1 R^-T. Accumulate its
 * diagonal one column at a time, including the mean correction for b0.
 * The projected and orthogonal parts of Q^T y give the two sums of squares. */
static int statistics(Call *call, Fit *fit, Value *out) {
  int p = fit->p, width = p + 1, df = fit->n - fit->rank - fit->constant;
  double *y = fit->data + p * fit->n;
  double model = 0, residual = 0;
  for (int i = 0; i < fit->rank; i++) {
    model += y[i] * y[i];
  }
  for (int i = fit->rank; i < fit->n; i++) {
    residual += y[i] * y[i];
  }
  /* A perfect fit can leave roundoff in the orthogonal component. */
  double tolerance = DBL_EPSILON * fit->n;
  if (residual <= tolerance * tolerance * model) {
    residual = 0;
  }
  double variance = df ? residual / df : 0;
  Value na = value_error(FORMULA_ERROR_MISSING);
  Value div = value_error(FORMULA_ERROR_DIVIDE);
  for (int i = width; i < 5 * width; i++) {
    out[i] = na;
  }
  out[2 * width] = model + residual ? finite_number(model / (model + residual)) : div;
  out[2 * width + 1] = df ? finite_number(sqrt(variance)) : div;
  out[3 * width] =
      variance && fit->rank ? finite_number(model / fit->rank / variance) : div;
  out[3 * width + 1] = value_number(df);
  out[4 * width] = finite_number(model);
  out[4 * width + 1] = finite_number(residual);
  double *diag = workspace(call, 1, width);
  if (!diag) {
    return FORMULA_ERROR_MEMORY;
  }
  memset(diag, 0, sizeof(double) * width);
  diag[p] = 1.0 / fit->n;
  /* The response and coefficients are no longer needed. */
  memset(y, 0, sizeof(double) * fit->rank);
  for (int i = 0; i < fit->rank; i++) {
    y[i] = 1;
    solve(fit, y, fit->beta);
    y[i] = 0;
    double correction = 0;
    for (int k = 0; k < fit->rank; k++) {
      int j = fit->active[k];
      diag[j] += fit->beta[j] * fit->beta[j];
      correction += fit->mean[j] * fit->beta[j];
    }
    diag[p] += correction * correction;
  }
  for (int j = 0; j <= p; j++) {
    if (j == p && !fit->constant) {
      continue;
    }
    out[width + (j == p ? p : p - 1 - j)] =
        df ? finite_number(sqrt(variance * diag[j])) : div;
  }
  return 0;
}

typedef enum { LINEAR, EXPONENTIAL, LOGARITHMIC } Model;

static Value regression(Call *call, bool predict, Model model) {
  bool exponential = model == EXPONENTIAL;
  View y, x, next;
  int error = view_of(call->context, call->args[0], &y);
  if (error) {
    return value_error(error);
  }
  bool across = y.rows == 1;
  if (!across && y.columns != 1) {
    return bad_value();
  }
  int n = across ? y.columns : y.rows, p = 1;
  if (given(call, 1)) {
    error = view_of(call->context, call->args[1], &x);
    if (error) {
      return value_error(error);
    }
    if ((across ? x.columns : x.rows) != n) {
      return model == LOGARITHMIC ? bad_number() : value_error(FORMULA_ERROR_MISSING);
    }
    p = across ? x.rows : x.columns;
  }
  if (n < 1 || p < 1) {
    return bad_value();
  }
  bool constant = logical_or(call, predict ? 3 : 2, true);
  bool stats = !predict && logical_or(call, 3, false);
  int rows = across ? 1 : n, columns = across ? n : 1;
  bool new_x = predict && given(call, 2);
  if (new_x) {
    error = view_of(call->context, call->args[2], &next);
    if (error) {
      return value_error(error);
    }
    if (p > 1 && (across ? next.rows : next.columns) != p) {
      return bad_value();
    }
    rows = p == 1 || !across ? next.rows : 1;
    columns = p == 1 || across ? next.columns : 1;
  }
  Fit fit = {.n = n, .p = p, .constant = constant};
  fit.data = workspace(call, n, p + 1);
  if (!fit.data) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  fit.mean = workspace(call, 1, p + 1);
  fit.beta = workspace(call, 1, p + 1);
  fit.active = formula_allocate(call->context->arena, sizeof(int) * p);
  if (!fit.mean || !fit.beta || !fit.active) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  double *response = fit.data + n * p;
  error = read_numbers(&y, false, response);
  if (error) {
    return value_error(error);
  }
  if (exponential) {
    for (int i = 0; i < n; i++) {
      if (response[i] <= 0) {
        return bad_number();
      }
      response[i] = log(response[i]);
    }
  }
  if (given(call, 1)) {
    error = read_numbers(&x, !across, fit.data);
    if (error) {
      return value_error(error);
    }
  } else {
    for (int i = 0; i < n; i++) {
      fit.data[i] = i + 1;
    }
  }
  /* LOGREG fits y directly, transforming only the predictor columns. */
  if (model == LOGARITHMIC) {
    for (int i = 0; i < n * p; i++) {
      if (fit.data[i] <= 0) {
        return bad_number();
      }
      fit.data[i] = log(fit.data[i]);
    }
  }
  double *points = NULL;
  if (predict) {
    if (rows < 1 || columns < 1 || rows > FORMULA_MATRIX_LIMIT / columns) {
      return bad_value();
    }
    points = workspace(call, rows * columns, p);
    if (!points) {
      return value_error(FORMULA_ERROR_MEMORY);
    }
    if (new_x) {
      error = read_numbers(&next, p > 1 && !across, points);
      if (error) {
        return value_error(error);
      }
    } else {
      memcpy(points, fit.data, sizeof(double) * n * p);
    }
  }
  triangularize(&fit);
  solve(&fit, response, fit.beta);
  if (predict) {
    Matrix *result = formula_matrix(call->context->arena, rows, columns);
    if (!result) {
      return value_error(FORMULA_ERROR_MEMORY);
    }
    for (int i = 0; i < rows * columns; i++) {
      double t = fit.mean[p];
      for (int j = 0; j < p; j++) {
        t += (points[j * rows * columns + i] - fit.mean[j]) * fit.beta[j];
      }
      result->values[i] = finite_number(exponential ? exp(t) : t);
    }
    return value_matrix(result);
  }
  Matrix *result = formula_matrix(call->context->arena, stats ? 5 : 1, p + 1);
  if (!result) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  double intercept = fit.mean[p];
  for (int j = 0; j < p; j++) {
    intercept -= fit.mean[j] * fit.beta[j];
    result->values[p - 1 - j] =
        finite_number(exponential ? exp(fit.beta[j]) : fit.beta[j]);
  }
  result->values[p] = finite_number(exponential ? exp(intercept) : intercept);
  if (stats) {
    error = statistics(call, &fit, result->values);
    if (error) {
      return value_error(error);
    }
  }
  return value_matrix(result);
}

static Value run_linest(Call *call) {
  return regression(call, false, LINEAR);
}

static Value run_logest(Call *call) {
  return regression(call, false, EXPONENTIAL);
}

static Value run_logreg(Call *call) {
  return regression(call, false, LOGARITHMIC);
}

static Value run_trend(Call *call) {
  return regression(call, true, LINEAR);
}

static Value run_growth(Call *call) {
  return regression(call, true, EXPONENTIAL);
}

/* LOGFIT, public Gnumeric function manual. For either direction measure x
 * from the nearer end of the domain in units of the observed width. A shift
 * d widths outside that end gives log(width*d) + log1p(x/d). */
typedef struct {
  int n;
  double *x, *y, *z;
  bool mirror;
} LogData;

typedef struct {
  double mean, slope, residual, gradient;
} LogTrial;

/* Variable projection (Golub and Pereyra, 1973). At a fixed shift the two
 * linear coefficients are ordinary least squares. Residuals are orthogonal
 * to 1 and z, so their inner product with dz/d(log d) gives the derivative
 * without differentiating the fitted coefficients. d = 0 denotes the linear
 * limit at infinity, used only to reject fits with no finite optimum. */
static LogTrial log_trial(LogData data, double d) {
  int n = data.n;
  double *x = data.x, *y = data.y, *z = data.z;
  for (int i = 0; i < n; i++) {
    double u = data.mirror ? 1 - x[i] : x[i];
    z[i] = d ? log1p(u / d) : u;
  }
  double mean = mean_of(z, n), cross = 0, squares = 0;
  for (int i = 0; i < n; i++) {
    double delta = z[i] - mean;
    cross += delta * y[i];
    squares += delta * delta;
  }
  double slope = cross / squares, residual = 0, gradient = 0;
  /* Subtract a multiple of z so the derivative vanishes at both endpoints.
   * This removes the nearly parallel component for shallow curves. */
  double scale = d ? 1 / ((1 + d) * log1p(1 / d)) : 0;
  for (int i = 0; i < n; i++) {
    double r = y[i] - slope * (z[i] - mean);
    residual += r * r;
    if (d) {
      double u = data.mirror ? 1 - x[i] : x[i];
      gradient += r * (u / (d + u) - scale * z[i]);
    }
  }
  return (LogTrial){mean, slope, residual, slope * gradient};
}

static bool three_distinct(const double *values, int n) {
  int second = 1;
  while (second < n && values[second] == values[0]) {
    second++;
  }
  for (int i = second + 1; i < n; i++) {
    if (values[i] != values[0] && values[i] != values[second]) {
      return true;
    }
  }
  return false;
}

static Value run_logfit(Call *call) {
  View ys, xs;
  int error = view_of(call->context, call->args[0], &ys);
  if (!error) {
    error = view_of(call->context, call->args[1], &xs);
  }
  if (error) {
    return value_error(error);
  }
  int64_t size = (int64_t)ys.rows * ys.columns;
  if (size < 3 || size != (int64_t)xs.rows * xs.columns) {
    return bad_number();
  }
  if (size > FORMULA_MATRIX_LIMIT / 3) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  int n = (int)size;
  double *x = workspace(call, n, 3);
  if (!x) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  double *y = x + n;
  error = read_numbers(&ys, false, y);
  if (!error) {
    error = read_numbers(&xs, false, x);
  }
  if (error) {
    return value_error(error);
  }
  if (!three_distinct(x, n) || !three_distinct(y, n)) {
    return bad_number();
  }
  double low = x[0], high = x[0], origin = y[0];
  for (int i = 0; i < n; i++) {
    low = fmin(low, x[i]);
    high = fmax(high, x[i]);
    y[i] -= origin;
  }
  double offset = mean_of(y, n), center = origin + offset;
  for (int i = 0; i < n; i++) {
    y[i] -= offset;
  }
  double width = high - low;
  if (!isfinite(width)) {
    return bad_number();
  }
  for (int i = 0; i < n; i++) {
    x[i] = (x[i] - low) / width;
  }
  LogData data = {n, x, y, y + n, false};
  double linear = log_trial(data, 0).residual;
  double total = squares_around(y, n, 0);
  double tolerance = DBL_EPSILON * n;
  if (linear <= tolerance * tolerance * total) {
    return bad_number();
  }
  /* Search both orientations on a geometric grid. Keep only interior
   * minima, then bisect the derivative in the best bracket. */
  double best = linear, shift = 0;
  int sign = 0;
  for (int direction = 1; direction >= -1; direction -= 2) {
    data.mirror = direction < 0;
    double d = 16 * DBL_EPSILON;
    LogTrial left = log_trial(data, d);
    for (int j = 0; j < 36; j++, d *= 4) {
      LogTrial right = log_trial(data, d * 4);
      if (left.gradient <= 0 && right.gradient >= 0 &&
          fmin(left.residual, right.residual) < best) {
        best = fmin(left.residual, right.residual);
        shift = d;
        sign = direction;
      }
      left = right;
    }
  }
  if (!sign) {
    return bad_number();
  }
  data.mirror = sign < 0;
  double lo = shift, hi = 4 * shift;
  for (int i = 0; i < 54; i++) {
    double mid = (lo + hi) / 2;
    if (mid == lo || mid == hi) {
      break;
    }
    if (log_trial(data, mid).gradient < 0) {
      lo = mid;
    } else {
      hi = mid;
    }
  }
  double d = (lo + hi) / 2;
  LogTrial fit = log_trial(data, d);
  double edge = sign > 0 ? low : high;
  double c = edge - sign * width * d;
  /* An exactly unshifted curve can leave a few ulps of shift after the
   * search. Confirm that model against the observations before using it. */
  if (sign * edge > 0 && fabs(c) <= 8 * tolerance * width) {
    double unshifted = sign * edge / width;
    LogTrial zero = log_trial(data, unshifted);
    if (zero.residual <= tolerance * tolerance * total) {
      fit = zero;
      c = 0;
      d = unshifted;
    }
  }
  double a = center - fit.slope * (fit.mean + log(width) + log(d));
  if (fabs(a) <= tolerance * fabs(center)) {
    a = 0;
  }
  if (!(fit.residual < linear) || !isfinite(a) || !isfinite(c) ||
      (sign > 0 ? c >= low : c <= high)) {
    return bad_number();
  }
  Matrix *result = formula_matrix(call->context->arena, 1, 5);
  if (!result) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  result->values[0] = value_number(sign);
  result->values[1] = value_number(a);
  result->values[2] = value_number(fit.slope);
  result->values[3] = value_number(c);
  result->values[4] =
      value_number(fit.residual <= tolerance * tolerance * total ? 0 : fit.residual);
  return value_matrix(result);
}

const FormulaFunction formula_matrices_functions[] = {
    {"GROWTH", "m|mmb", run_growth, NULL, false},
    {"LINEST", "m|mbb", run_linest, NULL, false},
    {"LOGEST", "m|mbb", run_logest, NULL, false},
    {"LOGFIT", "mm", run_logfit, NULL, false},
    {"LOGREG", "m|mbb", run_logreg, NULL, false},
    {"MDETERM", "m", run_mdeterm, NULL, false},
    {"MINVERSE", "m", run_minverse, NULL, false},
    {"MMULT", "mm", run_mmult, NULL, false},
    {"MUNIT", "n", run_munit, NULL, false},
    {"TREND", "m|mmb", run_trend, NULL, false},
    {NULL, NULL, NULL, NULL, false}};
