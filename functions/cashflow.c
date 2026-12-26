#include "functions.h"
#include "../../math/sum.h"

/* OpenFormula NPV. The first payment is one period after the valuation date. */
static Value run_npv(Call *call) {
  double rate = number_at(call, 0);
  Numbers flows = numbers_from(call, 1, call->count, false);
  if (flows.error) {
    return value_error(flows.error);
  }
  if (rate == -1) {
    return value_error(FORMULA_ERROR_DIVIDE);
  }
  for (int32_t i = 0; i < flows.count; i++) {
    flows.items[i] /= pow(1 + rate, i + 1);
  }
  return value_number(sum_of(flows.items, flows.count));
}

/* Log-sum-exp for one side of a payment schedule. The derivative of the
 * log present value with respect to log(1+rate) is minus the weighted
 * average payment time (Macaulay duration). NULL times mean regular periods. */
typedef struct {
  double log_value, duration;
} Discounted;

static Discounted discounted(const Numbers *flows, const double *times, double growth,
                             int sign) {
  double peak = -HUGE_VAL, total = 0, weighted = 0;
  for (int32_t i = 0; i < flows->count; i++) {
    double amount = sign * flows->items[i];
    if (amount <= 0) {
      continue;
    }
    double time = times ? times[i] : i;
    double term = log(amount) - time * growth;
    if (term > peak) {
      double scale = exp(peak - term);
      total *= scale;
      weighted *= scale;
      peak = term;
    }
    double weight = exp(term - peak);
    total += weight;
    weighted += time * weight;
  }
  if (total == 0) {
    return (Discounted){-HUGE_VAL, 0};
  }
  return (Discounted){peak + log(total), weighted / total};
}

/* OpenFormula MIRR. Compound receipts to maturity at the reinvestment
 * rate and discount expenses to time zero at the financing rate. */
static Value run_mirr(Call *call) {
  Numbers flows = numbers_from(call, 0, 1, false);
  if (flows.error) {
    return value_error(flows.error);
  }
  double finance = number_at(call, 1), reinvest = number_at(call, 2);
  if (finance <= -1 || reinvest <= -1) {
    return bad_number();
  }
  Discounted out = discounted(&flows, NULL, log1p(finance), -1);
  Discounted in = discounted(&flows, NULL, log1p(reinvest), 1);
  if (!is_finite(out.log_value) || !is_finite(in.log_value)) {
    return value_error(FORMULA_ERROR_DIVIDE);
  }
  double growth = (in.log_value - out.log_value) / (flows.count - 1);
  return value_number(expm1(growth + log1p(reinvest)));
}

/* OpenFormula IRR and XIRR solve for zero net present value. Newton's
 * method on the log ratio of receipts to expenses keeps rates above -1
 * and avoids raising a large discount factor to a large power. */
static Value return_rate(const Numbers *flows, const double *times, double guess) {
  if (guess <= -1) {
    return bad_number();
  }
  double growth = log1p(guess);
  for (int step = 0; step < 100; step++) {
    Discounted in = discounted(flows, times, growth, 1);
    Discounted out = discounted(flows, times, growth, -1);
    double residual = in.log_value - out.log_value;
    double slope = out.duration - in.duration;
    if (!is_finite(residual) || slope == 0) {
      return bad_number();
    }
    double change = residual / slope;
    growth -= change;
    if (!is_finite(growth)) {
      return bad_number();
    }
    if (fabs(change) < 1e-13 && fabs(residual) < 1e-11) {
      /* The log ratio loses digits near a root. Take a final Newton step
       * on the signed present value, accumulating small changes separately. */
      if (fabs(growth) < 1e-13 && sum_of(flows->items, flows->count) == 0) {
        return value_number(0);
      }
      ZiranSum value, derivative;
      ziran_sum_init(&value);
      ziran_sum_init(&derivative);
      for (int32_t i = 0; i < flows->count; i++) {
        double time = times ? times[i] : i, amount = flows->items[i];
        double exponent = -time * growth;
        double term = amount * exp(exponent);
        if (!is_finite(term) || !is_finite(term * time)) {
          return bad_number();
        }
        if (fabs(exponent) < .5) {
          ziran_sum_add(&value, amount);
          ziran_sum_add(&value, amount * expm1(exponent));
        } else {
          ziran_sum_add(&value, term);
        }
        ziran_sum_add(&derivative, -time * term);
      }
      double d = ziran_sum_result(&derivative, 0);
      if (d == 0) {
        return bad_number();
      }
      growth -= ziran_sum_result(&value, 0) / d;
      double rate = expm1(growth);
      return rate > -1 && is_finite(rate) ? value_number(rate) : bad_number();
    }
  }
  return bad_number();
}

static Value run_irr(Call *call) {
  Numbers flows = numbers_from(call, 0, 1, false);
  if (flows.error) {
    return value_error(flows.error);
  }
  return return_rate(&flows, NULL, number_or(call, 1, 0.1));
}

/* Microsoft Excel XNPV and XIRR, Remarks. Count whole days from the first
 * date on a fixed 365-day basis. Later entries need not be sorted. */
static Value dated_flows(Call *call, bool solve) {
  int first = solve ? 0 : 1;
  Value values = formula_as_matrix(call->context, call->args[first]);
  if (is_error(values)) {
    return values;
  }
  Value dates = formula_as_matrix(call->context, call->args[first + 1]);
  if (is_error(dates)) {
    return dates;
  }
  const Matrix *a = values.as.matrix, *b = dates.as.matrix;
  int32_t count = a->rows * a->columns;
  if (count != b->rows * b->columns || count == 0) {
    return bad_number();
  }
  Numbers flows = {0};
  flows.count = count;
  flows.items = formula_allocate(call->context->arena, (size_t)count * sizeof(double));
  double *times =
      formula_allocate(call->context->arena, (size_t)count * sizeof(double));
  if (!flows.items || !times) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  double start = 0;
  bool positive = false, negative = false;
  for (int32_t i = 0; i < count; i++) {
    Value amount = a->values[i], date = b->values[i];
    if (is_error(amount)) {
      return amount;
    }
    if (is_error(date)) {
      return date;
    }
    if (amount.kind != FORMULA_NUMBER || date.kind != FORMULA_NUMBER) {
      return bad_value();
    }
    double day = floor(date.as.number);
    if (i == 0) {
      start = day;
    }
    if (day < start || day < 0) {
      return bad_number();
    }
    times[i] = (day - start) / 365;
    flows.items[i] = amount.as.number;
    positive |= amount.as.number > 0;
    negative |= amount.as.number < 0;
  }
  if (!positive || !negative) {
    return bad_number();
  }
  if (solve) {
    return return_rate(&flows, times, number_or(call, 2, 0.1));
  }
  double rate = number_at(call, 0);
  if (rate <= -1) {
    return bad_number();
  }
  double growth = log1p(rate);
  for (int32_t i = 0; i < count; i++) {
    flows.items[i] *= exp(-times[i] * growth);
  }
  return value_number(sum_of(flows.items, count));
}

static Value run_xirr(Call *call) {
  return dated_flows(call, true);
}

static Value run_xnpv(Call *call) {
  return dated_flows(call, false);
}

const FormulaFunction formula_cashflow_functions[] = {
    {"IRR", "r|n", run_irr, NULL, false},   {"MIRR", "rnn", run_mirr, NULL, false},
    {"NPV", "nr*r", run_npv, NULL, false},  {"XIRR", "mm|n", run_xirr, NULL, false},
    {"XNPV", "nmm", run_xnpv, NULL, false}, {NULL, NULL, NULL, NULL, false}};
