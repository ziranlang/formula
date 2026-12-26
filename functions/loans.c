#include "functions.h"

/* ODF 1.3 Part 4, financial functions. The value of n unit payments at
 * maturity is the geometric sum ((1+r)^n-1)/r. Use the discounted form
 * for positive rates so long loans need no large intermediate powers. */
static double annuity(double r, double n) {
  return r == 0 ? n : expm1(n * log1p(r)) / r;
}

static double payment(double r, double n, double pv, double fv, bool due) {
  double ordinary = r > 0 ? (pv + fv * exp(-n * log1p(r))) / annuity(r, -n)
                          : -(pv * exp(n * log1p(r)) + fv) / annuity(r, n);
  return due ? ordinary / (1 + r) : ordinary;
}

static Value run_pmt(Call *call) {
  double r = number_at(call, 0), n = number_at(call, 1);
  if (r <= -1 || n == 0) {
    return bad_number();
  }
  return value_number(payment(r, n, number_at(call, 2), number_or(call, 3, 0),
                              logical_or(call, 4, false)));
}

static Value capital(Call *call, bool present) {
  double r = number_at(call, 0), n = number_at(call, 1);
  if (r <= -1) {
    return bad_number();
  }
  double p = number_at(call, 2) * (logical_or(call, 4, false) ? 1 + r : 1);
  double other = number_or(call, 3, 0);
  double periods = present ? -n : n;
  double sum = p * annuity(r, periods);
  return value_number((present ? sum : -sum) - other * exp(periods * log1p(r)));
}

static Value run_pv(Call *call) {
  return capital(call, true);
}

static Value run_fv(Call *call) {
  return capital(call, false);
}

static Value run_nper(Call *call) {
  double r = number_at(call, 0), p = number_at(call, 1);
  double pv = number_at(call, 2), fv = number_or(call, 3, 0);
  if (r <= -1) {
    return bad_number();
  }
  if (r == 0) {
    return p == 0 ? value_error(FORMULA_ERROR_DIVIDE) : value_number(-(pv + fv) / p);
  }
  double divisor = p * (logical_or(call, 4, false) ? 1 + r : 1) + pv * r;
  if (divisor == 0) {
    return bad_number();
  }
  return value_number(log1p(-r * (pv + fv) / divisor) / log1p(r));
}

/* Solve for log(1+rate) by bracketing around the supplied guess and
 * bisecting. Use present values above zero and future values below zero. */
static double loan_balance(Call *call, double x) {
  double n = number_at(call, 0), p = number_at(call, 1);
  double pv = number_at(call, 2), fv = number_or(call, 3, 0);
  if (x == 0) {
    return pv + fv + p * n;
  }
  double factor = exp(-fabs(x) * n);
  double sum = -expm1(-fabs(x) * n) / fabs(expm1(logical_or(call, 4, false) ? -x : x));
  return (x > 0 ? pv + fv * factor : fv + pv * factor) + p * sum;
}

static Value run_rate(Call *call) {
  double guess = number_or(call, 5, .1);
  if (number_at(call, 0) <= 0 || guess <= -1) {
    return bad_number();
  }
  double p = number_at(call, 1), pv = number_at(call, 2), fv = number_or(call, 3, 0);
  if ((p >= 0 && pv >= 0 && fv >= 0) || (p <= 0 && pv <= 0 && fv <= 0)) {
    return bad_number();
  }
  if (loan_balance(call, 0) == 0) {
    return value_number(0);
  }
  double center = log1p(guess), initial = loan_balance(call, center);
  if (initial == 0) {
    return value_number(guess);
  }
  for (double step = .001; step < 2048; step *= 2) {
    for (int side = -1; side <= 1; side += 2) {
      double a = center, b = center + side * step;
      if (b < -36.7) {
        b = -36.7;
      }
      if (b > 709) {
        b = 709;
      }
      double end = loan_balance(call, b);
      if (!is_finite(end) || (end < 0) == (initial < 0)) {
        continue;
      }
      for (int i = 0; i < 100; i++) {
        double mid = (a + b) / 2, y = loan_balance(call, mid);
        if (y == 0 || mid == a || mid == b) {
          return value_number(expm1(mid));
        }
        if ((y < 0) == (initial < 0)) {
          a = mid;
        } else {
          b = mid;
        }
      }
    }
  }
  return bad_number();
}

/* Principal payments grow by 1+r. Sum them as a geometric series in
 * constant time, separating the first payment when made in advance. */
static Value portion(Call *call, bool cumulative, bool interest) {
  double r = number_at(call, 0), n = number_at(call, cumulative ? 1 : 2);
  double pv = number_at(call, cumulative ? 2 : 3),
         fv = cumulative ? 0 : number_or(call, 4, 0);
  double first = number_at(call, cumulative ? 3 : 1),
         last = cumulative ? number_at(call, 4) : first;
  bool due = cumulative ? number_at(call, 5) == 1 : logical_or(call, 5, false);
  if (cumulative) {
    if (r <= 0 || pv <= 0 || (!due && number_at(call, 5) != 0)) {
      return bad_number();
    }
    n = floor(n);
    first = floor(first);
    last = floor(last);
  }
  if (r <= -1 || first < 1 || last < first || last > n) {
    return bad_number();
  }
  double p = payment(r, n, pv, fv, due), total = p * (last - first + 1);
  double principal = 0;
  if (due && first == 1) {
    principal = p;
    first++;
  }
  if (first <= last) {
    double count = last - first + 1;
    double offset = first - 1 - due;
    if (r > 0) {
      offset += count - n;
      count = -count;
      n = -n;
    }
    principal -=
        (pv + fv) * exp(offset * log1p(r)) * (annuity(r, count) / annuity(r, n));
  }
  return value_number(interest ? total - principal : principal);
}

static Value run_ipmt(Call *call) {
  return portion(call, false, true);
}

static Value run_ppmt(Call *call) {
  return portion(call, false, false);
}

static Value run_cumipmt(Call *call) {
  return portion(call, true, true);
}

static Value run_cumprinc(Call *call) {
  return portion(call, true, false);
}

static Value run_effect(Call *call) {
  double r = number_at(call, 0), n = floor(number_at(call, 1));
  return r <= 0 || n < 1 ? bad_number() : value_number(expm1(n * log1p(r / n)));
}

static Value run_nominal(Call *call) {
  double r = number_at(call, 0), n = floor(number_at(call, 1));
  return r <= 0 || n < 1 ? bad_number() : value_number(n * expm1(log1p(r) / n));
}

const FormulaFunction formula_loans_functions[] = {
    {"PMT", "nnn|nb", run_pmt, NULL, false},
    {"PV", "nnn|nb", run_pv, NULL, false},
    {"FV", "nnn|nb", run_fv, NULL, false},
    {"NPER", "nnn|nb", run_nper, NULL, false},
    {"RATE", "nnn|nbn", run_rate, NULL, false},
    {"IPMT", "nnnn|nb", run_ipmt, NULL, false},
    {"PPMT", "nnnn|nb", run_ppmt, NULL, false},
    {"CUMIPMT", "nnnnnn", run_cumipmt, NULL, false},
    {"CUMPRINC", "nnnnnn", run_cumprinc, NULL, false},
    {"EFFECT", "nn", run_effect, NULL, false},
    {"NOMINAL", "nn", run_nominal, NULL, false},
    {NULL, NULL, NULL, NULL, false}};
