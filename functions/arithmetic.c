#include "functions.h"
#include <float.h>

/* Elementary multiplicative functions, Hardy and Wright, An Introduction
 * to the Theory of Numbers. Work in the exact integer range of binary64. */
static Value arithmetic(Call *call) {
  double input = floor(number_at(call, 0));
  const char *name = call->function->name;
  bool prime = !strcmp(name, "ISPRIME"), factor = !strcmp(name, "PFACTOR");
  if (input < 1 || (factor && input == 1)) {
    return prime ? value_logical(false) : factor ? bad_value() : bad_number();
  }
  if (input >= 0x1p53) {
    return bad_number();
  }
  uint64_t n = (uint64_t)input, phi = n, radical = 1, divisors = 1;
  int mu = 1, omega = 0;
  double sigma = 1;
  for (uint64_t p = 2; p <= n / p; p += p == 2 ? 1 : 2) {
    if (n % p) {
      continue;
    }
    if (prime) {
      return value_logical(false);
    }
    if (factor) {
      return value_number((double)p);
    }
    phi -= phi / p;
    radical *= p;
    omega++;
    mu = -mu;
    int power = 0;
    double sum = 1;
    do {
      n /= p;
      power++;
      sum = 1 + sum * p;
    } while (n % p == 0);
    if (power > 1) {
      mu = 0;
    }
    sigma *= sum;
    divisors *= power + 1;
  }
  if (prime) {
    return value_logical(n > 1);
  }
  if (factor) {
    return value_number(input);
  }
  if (n > 1) {
    phi -= phi / n;
    radical *= n;
    omega++;
    mu = -mu;
    sigma *= 1 + n;
    divisors *= 2;
  }
  switch (name[3]) {
  case 'D':
    return value_number((double)divisors);
  case 'M':
    return value_number(mu);
  case 'O':
    return value_number(omega);
  case 'P':
    return value_number((double)phi);
  case 'R':
    return value_number((double)radical);
  default:
    return value_number(sigma);
  }
}

/* Sieve of Eratosthenes. Rosser's bound p_n < n(log n + log log n)
 * for n >= 6 gives the size needed to find the requested prime. */
static Value prime_table(Call *call) {
  bool nth = call->function->name[0] == 'I';
  double n = floor(number_at(call, 0));
  if (n < 1) {
    return nth ? bad_number() : value_number(0);
  }
  double end = nth ? (n < 6 ? 12 : ceil(n * (log(n) + log(log(n))))) : n;
  if (end > INT32_MAX) {
    return bad_number();
  }
  int64_t limit = (int64_t)end;
  size_t bytes = (size_t)(limit / 16 + 1);
  unsigned char *marked = formula_allocate(call->context->arena, bytes);
  if (!marked) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  memset(marked, 0, bytes);
  int count = limit >= 2;
  if (nth && n == 1) {
    return value_number(2);
  }
  for (int64_t i = 3; i <= limit; i += 2) {
    if (marked[i / 16] & (1u << ((i / 2) % 8))) {
      continue;
    }
    count++;
    if (nth && count == n) {
      return value_number((double)i);
    }
    for (int64_t j = i * i; j <= limit; j += 2 * i) {
      marked[j / 16] |= 1u << ((j / 2) % 8);
    }
  }
  return nth ? bad_number() : value_number(count);
}

/* Euler's generalized pentagonal number recurrence for partitions. */
static Value partitions(Call *call) {
  double input = floor(number_at(call, 0));
  if (input < 0 || input > 80000) {
    return bad_number();
  }
  int n = (int)input;
  double *p = formula_allocate(call->context->arena, (n + 1) * sizeof(double));
  if (!p) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  p[0] = 1;
  for (int i = 1; i <= n; i++) {
    double total = 0;
    for (int j = 1;; j++) {
      int k = i - j * (3 * j - 1) / 2;
      if (k < 0) {
        break;
      }
      double term = p[k] + (k >= j ? p[k - j] : 0);
      total += j % 2 ? term : -term;
    }
    p[i] = total;
  }
  return value_number(p[n]);
}

static Value fibonacci(Call *call) {
  double n = floor(number_at(call, 0));
  if (n < 1 || n > 1476) {
    return bad_number();
  }
  double a = 0, b = 1;
  for (int i = 1; i < n; i++) {
    double next = a + b;
    a = b;
    b = next;
  }
  return value_number(b);
}

/* C99 floating point characteristics. HEXREP uses little-endian byte order
 * as in the installed spreadsheet, independent of the host byte order. */
static Value floating(Call *call) {
  const char *name = call->function->name;
  if (!strcmp(name, "FLT.MAX")) {
    return value_number(DBL_MAX);
  }
  if (!strcmp(name, "FLT.MIN")) {
    return value_number(DBL_MIN);
  }
  if (!strcmp(name, "FLT.RADIX")) {
    return value_number(FLT_RADIX);
  }
  if (!strcmp(name, "FLT.NEXTAFTER")) {
    return value_number(nextafter(number_at(call, 0), number_at(call, 1)));
  }
  const char *hex = "0123456789abcdef";
  char *out = formula_allocate(call->context->arena, 16);
  if (!out) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  uint64_t bits;
  double x = number_at(call, 0);
  memcpy(&bits, &x, sizeof bits);
  for (int i = 0; i < 8; i++) {
    out[2 * i] = hex[(bits >> 4) & 15];
    out[2 * i + 1] = hex[bits & 15];
    bits >>= 8;
  }
  return value_text(out, 16);
}

const FormulaFunction formula_arithmetic_functions[] = {
    {"ISPRIME", "n", arithmetic, NULL, false},
    {"PFACTOR", "n", arithmetic, NULL, false},
    {"NT_D", "n", arithmetic, NULL, false},
    {"NT_MU", "n", arithmetic, NULL, false},
    {"NT_OMEGA", "n", arithmetic, NULL, false},
    {"NT_PHI", "n", arithmetic, NULL, false},
    {"NT_RADICAL", "n", arithmetic, NULL, false},
    {"NT_SIGMA", "n", arithmetic, NULL, false},
    {"ITHPRIME", "n", prime_table, NULL, false},
    {"NT_PI", "n", prime_table, NULL, false},
    {"PARTITIONS", "n", partitions, NULL, false},
    {"FIB", "n", fibonacci, NULL, false},
    {"FLT.MAX", "", floating, NULL, false},
    {"FLT.MIN", "", floating, NULL, false},
    {"FLT.RADIX", "", floating, NULL, false},
    {"FLT.NEXTAFTER", "nn", floating, NULL, false},
    {"HEXREP", "n", floating, NULL, false},
    {NULL, NULL, NULL, NULL, false}};
