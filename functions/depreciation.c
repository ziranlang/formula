#include "functions.h"

/* OpenFormula, SLN and SYD. SYD weights each period by the number of
 * periods left, including that period, over the sum of the years' digits. */
static Value run_sln(Call *call) {
  double life = number_at(call, 2);
  if (life == 0) {
    return value_error(FORMULA_ERROR_DIVIDE);
  }
  return value_number((number_at(call, 0) - number_at(call, 1)) / life);
}

static Value run_syd(Call *call) {
  double life = number_at(call, 2), period = number_at(call, 3);
  if (life <= 0 || period <= 0 || period > life) {
    return bad_number();
  }
  double weight = ((life - period + 1) / life) * (2 / (life + 1));
  return value_number((number_at(call, 0) - number_at(call, 1)) * weight);
}

/* Microsoft Excel DB function, Remarks. Only full years after the first
 * follow the geometric progression with the three-decimal rate. */
static Value run_db(Call *call) {
  double cost = number_at(call, 0), salvage = number_at(call, 1);
  double life = truncate(number_at(call, 2)), period = truncate(number_at(call, 3));
  double months = truncate(number_or(call, 4, 12));
  if (cost < 0 || salvage < 0 || life < 1 || months < 1 || months > 12 || period < 1 ||
      period > life + (months < 12)) {
    return bad_number();
  }
  if (cost == 0) {
    return value_number(0);
  }
  double rate = round_half_up(1 - pow(salvage / cost, 1 / life), 3);
  double first = cost * rate * (months / 12);
  if (period == 1) {
    return value_number(first);
  }
  double book = (cost - first) * pow(1 - rate, period - 2);
  return value_number(book * rate * (period > life ? (12 - months) / 12 : 1));
}

/* Microsoft Excel DDB function, Remarks. Before applying the salvage floor,
 * each complete period multiplies book value by 1 - rate. */
static double balance(double cost, double rate, double elapsed) {
  if (elapsed == 0) {
    return cost;
  }
  return rate >= 1 ? 0 : cost * exp(elapsed * log1p(-rate));
}

static double declining(double book, double salvage, double rate) {
  if (book <= salvage) {
    return 0;
  }
  return fmin(book * rate, book - salvage);
}

static Value run_ddb(Call *call) {
  double cost = number_at(call, 0), salvage = number_at(call, 1);
  double life = number_at(call, 2), period = number_at(call, 3);
  double factor = number_or(call, 4, 2);
  if (cost < 0 || salvage < 0 || life <= 0 || period < 1 || period > life ||
      factor <= 0) {
    return bad_number();
  }
  double rate = factor / life;
  return value_number(declining(balance(cost, rate, period - 1), salvage, rate));
}

/* Microsoft Excel VDB function. Find the first period where straight-line
 * wins. At elapsed t the test is book(t)*(1-rate*(life-t)) > salvage.
 * Its left side increases by book(t)*rate^2*(life-t-1) per full step,
 * so a binary search suffices even for schedules in very small time units. */
static double switch_at(double cost, double salvage, double life, double rate,
                        double end) {
  double low = 0, high = ceil(end);
  while (low < high) {
    double mid = floor(low + (high - low) / 2);
    if (mid >= high) {
      break;
    }
    double book = balance(cost, rate, mid);
    if ((book - salvage) / (life - mid) > book * rate) {
      high = mid;
    } else {
      if (mid + 1 == mid) {
        return high;
      }
      low = mid + 1;
    }
  }
  return high;
}

/* Prorate the two boundary periods and sum the intervening geometric series. */
static double interval(double cost, double salvage, double rate, double start,
                       double end) {
  double first = floor(start), last = floor(end);
  double book = balance(cost, rate, first);
  double amount = declining(book, salvage, rate);
  if (first == last) {
    return amount * (end - start);
  }
  double total = amount * (first + 1 - start);
  if (last > first + 1 && rate < 1) {
    double next = balance(cost, rate, first + 1);
    double fraction = -expm1((last - first - 1) * log1p(-rate));
    total += declining(next, salvage, fraction);
  }
  return total + declining(balance(cost, rate, last), salvage, rate) * (end - last);
}

static Value run_vdb(Call *call) {
  double cost = number_at(call, 0), salvage = number_at(call, 1);
  double life = number_at(call, 2), start = number_at(call, 3),
         end = number_at(call, 4);
  double factor = number_or(call, 5, 2);
  if (cost < 0 || salvage < 0 || life <= 0 || start < 0 || end < start || end > life ||
      factor <= 0) {
    return bad_number();
  }
  if (start == end || cost <= salvage) {
    return value_number(0);
  }
  double rate = factor / life, change = end;
  if (!logical_or(call, 6, false)) {
    change = switch_at(cost, salvage, life, rate, end);
  }
  double total = 0;
  if (start < change) {
    total = interval(cost, salvage, rate, start, fmin(change, end));
  }
  if (change < end) {
    double remaining = balance(cost, rate, change) - salvage;
    total += remaining * ((end - fmax(start, change)) / (life - change));
  }
  return value_number(total);
}

const FormulaFunction formula_depreciation_functions[] = {
    {"DB", "nnnn|n", run_db, NULL, false},     {"DDB", "nnnn|n", run_ddb, NULL, false},
    {"SLN", "nnn", run_sln, NULL, false},      {"SYD", "nnnn", run_syd, NULL, false},
    {"VDB", "nnnnn|nb", run_vdb, NULL, false}, {NULL, NULL, NULL, NULL, false}};
