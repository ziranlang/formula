#include "functions.h"

#include "../../math/ziran_linalg.h"

/* Keep the matrix argument rules of MMULT and MINVERSE. The math kernels
 * use row-major complex buffers, but these worksheet functions are real. */
static int read_matrix(Call *call, int arg, View *v, double complex **data) {
  int error = view_of(call->context, call->args[arg], v);
  if (error) {
    return error;
  }
  if (v->rows < 1 || v->columns < 1 || v->rows > FORMULA_MATRIX_LIMIT / v->columns) {
    return FORMULA_ERROR_VALUE;
  }
  *data = formula_allocate(call->context->arena, sizeof **data * v->rows * v->columns);
  if (!*data) {
    return FORMULA_ERROR_MEMORY;
  }
  for (int i = 0; i < v->rows; i++) {
    for (int j = 0; j < v->columns; j++) {
      Value x = view_at(v, i, j);
      if (x.kind != FORMULA_NUMBER) {
        return is_error(x) ? x.error : FORMULA_ERROR_VALUE;
      }
      (*data)[i * v->columns + j] = x.as.number;
    }
  }
  return 0;
}

static Value real_matrix(Call *call, int rows, int columns, const double complex *a) {
  Matrix *result = formula_matrix(call->context->arena, rows, columns);
  if (!result) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  for (int i = 0; i < rows * columns; i++) {
    if (!isfinite(creal(a[i]))) {
      return bad_number();
    }
    result->values[i] = value_number(creal(a[i]));
  }
  return value_matrix(result);
}

/* Golub & Van Loan, Matrix Computations, Cholesky factorization. Evaluate
 * entry by entry because the worksheet retains zeros and earlier factors
 * even when a later pivot is negative or a division is undefined. */
static Value cholesky(Call *call, double complex *a, int n) {
  Matrix *result = formula_matrix(call->context->arena, n, n);
  if (!result) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  for (int i = 0; i < n; i++) {
    for (int j = 0; j < n; j++) {
      double x = 0;
      if (j <= i) {
        x = creal(a[i * n + j]);
        for (int k = 0; k < j; k++) {
          x -= creal(a[i * n + k]) * creal(a[j * n + k]);
        }
        double pivot = creal(a[j * n + j]);
        x = i == j ? sqrt(x) : pivot == 0 ? NAN : x / pivot;
      }
      a[i * n + j] = x;
      result->values[i * n + j] = isfinite(x) ? value_number(x) : bad_number();
    }
  }
  return value_matrix(result);
}

/* Cyclic Jacobi (Golub & Van Loan, Matrix Computations). The spreadsheet
 * puts each eigenvalue above its unit vector, largest magnitude first.
 * Scale by a power of two to keep diagonal differences representable. */
static Value eigen(Call *call, double complex *a, int n) {
  FormulaArena *arena = call->context->arena;
  double complex *q = formula_allocate(arena, sizeof *q * n * n);
  Matrix *result = formula_matrix(arena, n + 1, n);
  int *order = formula_allocate(arena, sizeof *order * n);
  if (!q || !result || !order) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  double largest = 0;
  for (int i = 0; i < n * n; i++) {
    largest = fmax(largest, fabs(creal(a[i])));
  }
  int shift;
  frexp(largest, &shift);
  if (shift > -900 && shift < 900) {
    shift = 0;
  }
  for (int i = 0; i < n * n; i++) {
    a[i] = ldexp(creal(a[i]), -shift);
  }
  if (!ziran_la_symmetric(a, n, q, 0)) {
    return bad_number();
  }
  /* Preserve the kernel's basis order for repeated eigenvalues. Put
   * positive values before negative values of the same magnitude. */
  for (int i = 0; i < n; i++) {
    int pos = i;
    double x = creal(a[i * n + i]);
    while (pos > 0) {
      int prev = order[pos - 1];
      double y = creal(a[prev * n + prev]);
      if (fabs(y) > fabs(x) || (fabs(y) == fabs(x) && y >= x)) {
        break;
      }
      order[pos--] = prev;
    }
    order[pos] = i;
  }
  for (int j = 0; j < n; j++) {
    int k = order[j];
    double lambda = ldexp(creal(a[k * n + k]), shift);
    if (!isfinite(lambda)) {
      return bad_number();
    }
    result->values[j] = value_number(lambda);
    for (int i = 0; i < n; i++) {
      result->values[(i + 1) * n + j] = value_number(creal(q[i * n + k]));
    }
  }
  return value_matrix(result);
}

static Value run_symmetric(Call *call) {
  View v;
  double complex *a;
  int error = read_matrix(call, 0, &v, &a);
  if (error) {
    return value_error(error);
  }
  int n = v.rows;
  if (v.columns != n) {
    return bad_value();
  }
  /* Both functions use the symmetric part (A + A^T)/2. */
  for (int i = 1; i < n; i++) {
    for (int j = 0; j < i; j++) {
      double x = creal(a[i * n + j]), y = creal(a[j * n + i]);
      double sum = x + y;
      a[i * n + j] = isfinite(sum) ? sum / 2 : x / 2 + y / 2;
    }
  }
  return !strcmp(call->function->name, "EIGEN") ? eigen(call, a, n)
                                                : cholesky(call, a, n);
}

/* Partial-pivot LU (Golub & Van Loan, Matrix Computations). Factor once
 * for all right-hand sides. */
static Value run_linsolve(Call *call) {
  View left, right;
  double complex *a, *b;
  int error = read_matrix(call, 0, &left, &a);
  if (!error) {
    error = read_matrix(call, 1, &right, &b);
  }
  if (error) {
    return value_error(error);
  }
  int n = left.rows;
  if (left.columns != n || right.rows != n) {
    return bad_value();
  }
  int *pivots = formula_allocate(call->context->arena, sizeof *pivots * n);
  if (!pivots) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  double logdet;
  if (ziran_la_lu_factor(a, n, pivots, &logdet) == 0) {
    return bad_number();
  }
  ziran_la_lu_solve(a, n, pivots, b, right.columns);
  return real_matrix(call, n, right.columns, b);
}

/* Golub & Van Loan, Matrix Computations, reduced SVD. For A = U S V^T,
 * A+ = V S+ U^T. Leverages are the diagonal of U U^T for a full-column-
 * rank design, so there is no need to allocate a square projection matrix. */
static Value run_svd(Call *call) {
  View input;
  double complex *a;
  int error = read_matrix(call, 0, &input, &a);
  if (error) {
    return value_error(error);
  }
  int m = input.rows, n = input.columns, k = ziran_la_min(m, n);
  bool leverage = !strcmp(call->function->name, "LEVERAGE");
  double tolerance = number_or(call, 1, DBL_EPSILON * ziran_la_max(m, n));
  if (tolerance < 0 || (leverage && m < n)) {
    return bad_number();
  }
  FormulaArena *arena = call->context->arena;
  double *s = formula_allocate(arena, sizeof *s * k);
  double complex *u = formula_allocate(arena, sizeof *u * m * k);
  double complex *v = formula_allocate(arena, sizeof *v * n * k);
  if (!s || !u || !v) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  if (!ziran_la_jacobi_svd(a, m, n, s, u, v, 0, NULL) || !isfinite(s[0])) {
    return bad_number();
  }
  int rank = 0;
  while (rank < k && s[rank] > tolerance * s[0]) {
    rank++;
  }
  if (!leverage) {
    ziran_la_pinv(u, s, v, m, n, rank, a);
    return real_matrix(call, n, m, a);
  }
  if (rank < n) {
    return bad_number();
  }
  for (int i = 0; i < m; i++) {
    double sum = 0;
    for (int j = 0; j < n; j++) {
      double x = creal(u[i * n + j]);
      sum += x * x;
    }
    a[i] = sum;
  }
  return real_matrix(call, m, 1, a);
}

const FormulaFunction formula_algebra_functions[] = {
    {"CHOLESKY", "m", run_symmetric, NULL, false},
    {"EIGEN", "m", run_symmetric, NULL, false},
    {"LEVERAGE", "m", run_svd, NULL, false},
    {"LINSOLVE", "mm", run_linsolve, NULL, false},
    {"MPSEUDOINVERSE", "m|n", run_svd, NULL, false},
    {NULL, NULL, NULL, NULL, false}};
