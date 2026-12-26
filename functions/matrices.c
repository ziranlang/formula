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

static Value regression(Call *call, bool predict, bool exponential) {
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
      return value_error(FORMULA_ERROR_MISSING);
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
  return regression(call, false, false);
}

static Value run_logest(Call *call) {
  return regression(call, false, true);
}

static Value run_trend(Call *call) {
  return regression(call, true, false);
}

static Value run_growth(Call *call) {
  return regression(call, true, true);
}

const FormulaFunction formula_matrices_functions[] = {
    {"GROWTH", "m|mmb", run_growth, NULL, false},
    {"LINEST", "m|mbb", run_linest, NULL, false},
    {"LOGEST", "m|mbb", run_logest, NULL, false},
    {"MDETERM", "m", run_mdeterm, NULL, false},
    {"MINVERSE", "m", run_minverse, NULL, false},
    {"MMULT", "mm", run_mmult, NULL, false},
    {"MUNIT", "n", run_munit, NULL, false},
    {"TREND", "m|mmb", run_trend, NULL, false},
    {NULL, NULL, NULL, NULL, false}};
