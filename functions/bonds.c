#include "functions.h"
#include "../dates.h"

/* Use the workbook's YEARFRAC conventions, including its 1904 calendar and
 * its separate US bond and European 30/360 rules (OpenFormula YEARFRAC). */
static double years_between(Call *call, double start, double end, int basis) {
  const FormulaFunction *fn = formula_function("YEARFRAC", 8);
  Value args[] = {value_number(start), value_number(end), value_number(basis)};
  Call fraction = {call->context, fn, 3, args, NULL};
  Value result = fn->run(&fraction);
  return is_error(result) ? NAN : result.as.number;
}

static bool bond_date(Call *call, double serial) {
  FormulaDate date;
  return serial >= 0 && formula_date(serial, call->context->from_1904, &date);
}

static bool bond_dates(Call *call, double start, double end, int basis) {
  return basis >= 0 && basis <= 4 && start < end && bond_date(call, start) &&
         bond_date(call, end);
}

static double bond_days(Call *call, double start, double end, int basis) {
  return basis == 0 || basis == 4 ? round(360 * years_between(call, start, end, basis))
                                  : end - start;
}

/* OpenFormula COUP* functions. Generate every payment from the original
 * anchor so a short February cannot change later coupon days. */
typedef struct {
  Call *call;
  double anchor;
  int frequency, basis;
  bool month_end;
} Schedule;

typedef struct {
  double previous, next, length, elapsed, remaining;
  int index;
} Coupon;

static bool schedule_of(Schedule *s, Call *call, double anchor, int frequency,
                        int basis, bool end) {
  FormulaDate date;
  if ((frequency != 1 && frequency != 2 && frequency != 4) || basis < 0 || basis > 4 ||
      !formula_date(anchor, call->context->from_1904, &date)) {
    return false;
  }
  *s = (Schedule){call, anchor, frequency, basis,
                  end && date.day == ziran_days_in_month(date.year, date.month)};
  return true;
}

static bool coupon_date(const Schedule *s, int index, double *day) {
  bool epoch = s->call->context->from_1904;
  FormulaDate date;
  if (!formula_add_months(s->anchor, index * (12 / s->frequency), epoch, day) ||
      !formula_date(*day, epoch, &date)) {
    return false;
  }
  if (s->month_end) {
    *day += ziran_days_in_month(date.year, date.month) - date.day;
  }
  return true;
}

static bool coupon_at(const Schedule *s, double settlement, Coupon *c) {
  bool epoch = s->call->context->from_1904;
  FormulaDate a, b;
  if (!formula_date(s->anchor, epoch, &a) || !formula_date(settlement, epoch, &b)) {
    return false;
  }
  int months = (b.year - a.year) * 12 + b.month - a.month;
  int step = 12 / s->frequency;
  c->index = (int)floor((double)months / step);
  if (!coupon_date(s, c->index, &c->previous)) {
    return false;
  }
  if (c->previous > settlement && !coupon_date(s, --c->index, &c->previous)) {
    return false;
  }
  if (!coupon_date(s, c->index + 1, &c->next)) {
    return false;
  }
  c->length = s->basis == 1 ? c->next - c->previous
                            : (s->basis == 3 ? 365.0 : 360.0) / s->frequency;
  c->elapsed = bond_days(s->call, c->previous, settlement, s->basis);
  c->remaining =
      s->basis == 0 || s->basis == 4 ? c->length - c->elapsed : c->next - settlement;
  return c->length > 0;
}

static Value run_coupon(Call *call) {
  double start = floor(number_at(call, 0)), end = floor(number_at(call, 1));
  int basis = choice_or(call, 3, 0);
  Schedule s;
  Coupon c;
  if (!bond_dates(call, start, end, basis) ||
      !schedule_of(&s, call, end, choice_or(call, 2, 0), basis,
                   logical_or(call, 4, true)) ||
      !coupon_at(&s, start, &c)) {
    return bad_number();
  }
  const char *name = call->function->name;
  if (!strcmp(name, "COUPPCD")) {
    return value_number(c.previous);
  }
  if (!strcmp(name, "COUPNCD")) {
    return value_number(c.next);
  }
  if (!strcmp(name, "COUPNUM")) {
    return value_number(-c.index);
  }
  if (!strcmp(name, "COUPDAYBS")) {
    return value_number(c.elapsed);
  }
  if (!strcmp(name, "COUPDAYSNC")) {
    return value_number(c.remaining);
  }
  return value_number(c.length);
}

/* Microsoft Excel ACCRINT and odd coupon definitions. Split an interval
 * into its first and last partial quasi-coupons and any whole ones. */
static double coupon_units(const Schedule *s, double start, double end) {
  Coupon a, b;
  if (!coupon_at(s, start, &a)) {
    return NAN;
  }
  if (end <= a.next) {
    return bond_days(s->call, start, end, s->basis) / a.length;
  }
  if (!coupon_at(s, end, &b)) {
    return NAN;
  }
  return bond_days(s->call, start, a.next, s->basis) / a.length +
         (b.index - a.index - 1) + b.elapsed / b.length;
}

static Value run_accrint(Call *call) {
  double issue = floor(number_at(call, 0)), first = floor(number_at(call, 1));
  double settlement = floor(number_at(call, 2)), rate = number_at(call, 3);
  double par = number_or(call, 4, 1000);
  int freq = choice_or(call, 5, 0), basis = choice_or(call, 6, 0);
  Schedule s;
  if (!bond_dates(call, issue, settlement, basis) || first <= issue || rate <= 0 ||
      par <= 0 || !schedule_of(&s, call, first, freq, basis, true)) {
    return bad_number();
  }
  if (!logical_or(call, 7, true) && settlement > first) {
    issue = first;
  }
  return value_number(par * rate / freq * coupon_units(&s, issue, settlement));
}

static Value run_accrintm(Call *call) {
  double issue = floor(number_at(call, 0)), settlement = floor(number_at(call, 1));
  double rate = number_at(call, 2), par = number_or(call, 3, 1000);
  int basis = choice_or(call, 4, 0);
  if (!bond_dates(call, issue, settlement, basis) || rate <= 0 || par <= 0) {
    return bad_number();
  }
  return value_number(par * rate * years_between(call, issue, settlement, basis));
}

/* OpenFormula PRICE and Microsoft Excel ODDFPRICE. The first coupon can
 * have a different amount and delay. The remaining payments form an annuity.
 * A regular bond with only one payment left uses simple interest. */
typedef struct {
  double coupon, first, accrued, delay, redemption;
  int count, frequency;
  bool simple;
} Bond;

static double clean_price(const Bond *b, double yield) {
  double r = yield / b->frequency;
  if (b->simple) {
    return (b->redemption + b->first) / (1 + r * b->delay) - b->accrued;
  }
  double growth = log1p(r);
  double n = b->count - 1;
  double annuity = r == 0 ? n : -expm1(-n * growth) / r;
  return (b->first + b->coupon * annuity + b->redemption * exp(-n * growth)) *
             exp(-b->delay * growth) -
         b->accrued;
}

/* For nonnegative coupons the dirty price decreases with yield. Bisect
 * in log(1 + yield/frequency), including yields below zero. */
static Value bond_yield(const Bond *b, double price) {
  if (price <= 0) {
    return bad_number();
  }
  if (b->simple) {
    if (b->delay <= 0) {
      return bad_number();
    }
    return value_number(((b->redemption + b->first) / (price + b->accrued) - 1) *
                        b->frequency / b->delay);
  }
  double low = -36, high = 1;
  while (high < 700 && clean_price(b, b->frequency * expm1(high)) > price) {
    high *= 2;
  }
  high = fmin(high, 700);
  if (clean_price(b, b->frequency * expm1(high)) > price) {
    return bad_number();
  }
  for (int i = 0; i < 100; i++) {
    double mid = (low + high) / 2;
    double y = b->frequency * expm1(mid);
    double p = clean_price(b, y);
    if (p == price) {
      return value_number(y);
    }
    if (p > price) {
      low = mid;
    } else {
      high = mid;
    }
  }
  return value_number(b->frequency * expm1((low + high) / 2));
}

/* Macaulay duration is the present-value-weighted mean payment time.
 * The discount to the first payment cancels from numerator and denominator. */
static Value duration_of(const Bond *b, double yield, bool modified) {
  double factor = 1 + yield / b->frequency;
  if (b->coupon == 0) {
    return value_number((b->delay + b->count - 1) / b->frequency /
                        (modified ? factor : 1));
  }
  double discount = 1, total = 0, weighted = 0;
  for (int i = 0; i < b->count; i++) {
    double flow = b->coupon + (i == b->count - 1 ? b->redemption : 0);
    total += flow * discount;
    weighted += (b->delay + i) * flow * discount;
    discount /= factor;
  }
  return value_number(weighted / total / b->frequency / (modified ? factor : 1));
}

static Value run_bond(Call *call) {
  const char *name = call->function->name;
  bool duration = !strcmp(name, "DURATION") || !strcmp(name, "MDURATION");
  bool odd = name[0] == 'O';
  bool solve = !strcmp(name, "YIELD") || !strcmp(name, "ODDFYIELD");
  double start = floor(number_at(call, 0)), end = floor(number_at(call, 1));
  int i = odd ? 4 : 2;
  double rate = number_at(call, i++), quote = number_at(call, i++);
  double redemption = duration ? 100 : number_at(call, i++);
  int freq = choice_or(call, i, 0), basis = choice_or(call, i + 1, 0);
  Schedule s;
  Coupon c;
  if (!bond_dates(call, start, end, basis) || rate < 0 || (!solve && quote < 0) ||
      redemption <= 0 || !schedule_of(&s, call, end, freq, basis, true) ||
      !coupon_at(&s, start, &c)) {
    return bad_number();
  }
  double coupon = 100 * rate / freq;
  Bond bond = {coupon,
               coupon,
               coupon * c.elapsed / c.length,
               c.remaining / c.length,
               redemption,
               -c.index,
               freq,
               c.index == -1};
  if (duration) {
    return duration_of(&bond, quote, name[0] == 'M');
  }
  if (odd) {
    double issue = floor(number_at(call, 2)), first = floor(number_at(call, 3));
    if (!bond_date(call, issue) || issue >= start || first <= start || first >= end ||
        !coupon_at(&s, first, &c) || c.previous != first) {
      return bad_number();
    }
    bond.count = 1 - c.index;
    bond.first = coupon * coupon_units(&s, issue, first);
    bond.accrued = coupon * coupon_units(&s, issue, start);
    bond.delay = coupon_units(&s, start, first);
    bond.simple = false;
  }
  return solve ? bond_yield(&bond, quote) : value_number(clean_price(&bond, quote));
}

/* Microsoft Excel ODDLPRICE and ODDLYIELD. Prorate the final coupon from
 * the last regular date and discount the combined maturity payment once. */
static Value run_odd_last(Call *call) {
  double start = floor(number_at(call, 0)), end = floor(number_at(call, 1));
  double last = floor(number_at(call, 2)), rate = number_at(call, 3);
  double quote = number_at(call, 4), redemption = number_at(call, 5);
  int freq = choice_or(call, 6, 0), basis = choice_or(call, 7, 0);
  Schedule s;
  bool solve = !strcmp(call->function->name, "ODDLYIELD");
  if (!bond_dates(call, start, end, basis) || !bond_date(call, last) || last >= start ||
      rate < 0 || quote < 0 || redemption <= 0 ||
      !schedule_of(&s, call, last, freq, basis, true)) {
    return bad_number();
  }
  double coupon = 100 * rate / freq;
  Bond b = {coupon,
            coupon * coupon_units(&s, last, end),
            coupon * coupon_units(&s, last, start),
            coupon_units(&s, start, end),
            redemption,
            1,
            freq,
            true};
  return solve ? bond_yield(&b, quote) : value_number(clean_price(&b, quote));
}

/* OpenFormula discount securities. DISC uses face value as the denominator,
 * whereas INTRATE and YIELDDISC measure return on the amount invested. */
static Value run_discount(Call *call) {
  double start = floor(number_at(call, 0)), end = floor(number_at(call, 1));
  double x = number_at(call, 2), y = number_at(call, 3);
  int basis = choice_or(call, 4, 0);
  if (!bond_dates(call, start, end, basis) || x <= 0 || y <= 0) {
    return bad_number();
  }
  double term = years_between(call, start, end, basis);
  const char *name = call->function->name;
  if (!strcmp(name, "PRICEDISC")) {
    return value_number(y * (1 - x * term));
  }
  if (!strcmp(name, "RECEIVED")) {
    return y * term >= 1 ? bad_number() : value_number(x / (1 - y * term));
  }
  if (term == 0) {
    return value_error(FORMULA_ERROR_DIVIDE);
  }
  return value_number((y - x) / (!strcmp(name, "DISC") ? y : x) / term);
}

/* OpenFormula PRICEMAT and YIELDMAT. Pay all interest at maturity and
 * deduct the interest earned before the buyer's settlement date. */
static Value run_maturity(Call *call) {
  double start = floor(number_at(call, 0)), end = floor(number_at(call, 1));
  double issue = floor(number_at(call, 2)), rate = number_at(call, 3),
         quote = number_at(call, 4);
  int basis = choice_or(call, 5, 0);
  bool solve = !strcmp(call->function->name, "YIELDMAT");
  if (!bond_dates(call, start, end, basis) || !bond_date(call, issue) ||
      issue > start || rate < 0 || quote < 0 || (solve && quote == 0)) {
    return bad_number();
  }
  double face = 100 * (1 + rate * years_between(call, issue, end, basis));
  double accrued = 100 * rate * years_between(call, issue, start, basis);
  double term = years_between(call, start, end, basis);
  if (solve && term == 0) {
    return value_error(FORMULA_ERROR_DIVIDE);
  }
  return value_number(solve ? (face / (quote + accrued) - 1) / term
                            : face / (1 + quote * term) - accrued);
}

/* Microsoft Excel TBILLPRICE, TBILLYIELD and TBILLEQ, Remarks. */
static Value run_bill(Call *call) {
  double start = floor(number_at(call, 0)), end = floor(number_at(call, 1));
  double quote = number_at(call, 2), days = end - start;
  if (!bond_dates(call, start, end, 2) || quote <= 0 || days > 366) {
    return bad_number();
  }
  if (days == 366) {
    double anniversary;
    if (!formula_add_months(start, 12, call->context->from_1904, &anniversary) ||
        end > anniversary) {
      return bad_number();
    }
  }
  const char *name = call->function->name;
  if (!strcmp(name, "TBILLYIELD")) {
    return value_number((100 - quote) / quote * 360 / days);
  }
  double net = 360 - quote * days;
  if (net <= 0) {
    return bad_number();
  }
  return value_number(!strcmp(name, "TBILLEQ") ? 365 * quote / net : 100 * net / 360);
}

/* OpenFormula DOLLARDE and DOLLARFR. The denominator determines the number
 * of decimal places occupied by the quoted numerator. */
static Value run_dollar(Call *call) {
  double price = number_at(call, 0), denominator = floor(number_at(call, 1));
  if (denominator < 0) {
    return bad_number();
  }
  if (denominator == 0) {
    return value_error(FORMULA_ERROR_DIVIDE);
  }
  double scale = pow(10, ceil(log10(denominator)));
  double ratio =
      call->function->name[6] == 'D' ? scale / denominator : denominator / scale;
  return value_number(truncate(price) + (price - truncate(price)) * ratio);
}

/* OpenFormula FVSCHEDULE compounds sequential rates. Empty entries are
 * zero rates, while nonnumeric entries are invalid. */
static Value run_fvschedule(Call *call) {
  View schedule;
  int error = view_of(call->context, call->args[1], &schedule);
  if (error) {
    return value_error(error);
  }
  double result = number_at(call, 0);
  for (int32_t r = 0; r < schedule.rows; r++) {
    for (int32_t c = 0; c < schedule.columns; c++) {
      Value rate = view_at(&schedule, r, c);
      if (is_error(rate)) {
        return rate;
      }
      if (rate.kind == FORMULA_EMPTY) {
        continue;
      }
      if (rate.kind != FORMULA_NUMBER) {
        return bad_value();
      }
      result *= 1 + rate.as.number;
    }
  }
  return value_number(result);
}

/* OpenFormula ISPMT: equal principal repayments, periods counted from zero. */
static Value run_ispmt(Call *call) {
  double periods = number_at(call, 2);
  if (periods == 0) {
    return value_error(FORMULA_ERROR_DIVIDE);
  }
  return value_number(number_at(call, 3) * number_at(call, 0) *
                      (number_at(call, 1) / periods - 1));
}

/* OpenFormula PDURATION (also G_DURATION) and RRI invert FV=PV*(1+r)^n. */
static Value run_growth(Call *call) {
  double x = number_at(call, 0), pv = number_at(call, 1), fv = number_at(call, 2);
  if (x <= 0) {
    return bad_number();
  }
  if (call->function->name[0] == 'R') {
    if (pv == 0 || (fv != 0 && (pv < 0) != (fv < 0))) {
      return bad_number();
    }
    return value_number(fv == 0 ? -1 : expm1((log(fabs(fv)) - log(fabs(pv))) / x));
  }
  if (pv <= 0 || fv <= 0) {
    return bad_number();
  }
  return value_number((log(fv) - log(pv)) / log1p(x));
}

/* Microsoft Excel AMORLINC and AMORDEGRC. The acquisition period is
 * prorated. Declining depreciation uses the life-dependent coefficient,
 * rounding each charge before calculating the next book value. */
static Value run_amor(Call *call) {
  double cost = number_at(call, 0), start = floor(number_at(call, 1));
  double end = floor(number_at(call, 2)), salvage = number_at(call, 3);
  double period = floor(number_at(call, 4)), rate = number_at(call, 5);
  int basis = choice_or(call, 6, 0);
  if (!bond_dates(call, start, end, basis) || basis == 2 || cost < 0 || salvage < 0 ||
      salvage > cost || period < 0 || rate <= 0) {
    return bad_number();
  }
  double fraction = years_between(call, start, end, basis), limit = cost - salvage;
  if (!strcmp(call->function->name, "AMORLINC")) {
    double annual = cost * rate;
    if (period == 0) {
      return value_number(fmin(limit, annual * fraction));
    }
    return value_number(
        fmax(0, fmin(annual, limit - annual * (fraction + period - 1))));
  }
  double life = 1 / rate;
  if (life < 3 || (life > 4 && life < 5)) {
    return bad_number();
  }
  double factor = rate * (life <= 4 ? 1.5 : life <= 6 ? 2 : 2.5);
  double charge = fmin(limit, round_half_up(cost * factor * fraction, 0));
  if (period == 0) {
    return value_number(charge);
  }
  double last = ceil(life) - (fraction >= 1 ? 1 : 0);
  if (period > last) {
    return value_number(0);
  }
  double book = cost - charge;
  for (double i = 1; i <= period; i++) {
    double remaining = book - salvage;
    if (remaining <= 0) {
      return value_number(0);
    }
    if (i == last) {
      return value_number(remaining);
    }
    charge = fmin(remaining,
                  round_half_up(i == last - 1 ? remaining / 2 : book * factor, 0));
    if (book - charge == book) {
      if (period < last - 1) {
        return value_number(charge);
      }
      if (period == last - 1) {
        return value_number(round_half_up(remaining / 2, 0));
      }
      return value_number(remaining - round_half_up(remaining / 2, 0));
    }
    book -= charge;
  }
  return value_number(charge);
}

/* Council Regulation (EC) 2866/98 as amended, irrevocable national units
 * per euro. Microsoft Excel EUROCONVERT specifies the rounding precision. */
typedef struct {
  const char *code;
  double rate;
  int digits;
} Currency;

static const Currency *euro_currency(Value code) {
  static const Currency rates[] = {
      {"EUR", 1, 2},        {"ATS", 13.7603, 2},  {"BEF", 40.3399, 0},
      {"BGN", 1.95583, 2},  {"CYP", 0.585274, 2}, {"DEM", 1.95583, 2},
      {"EEK", 15.6466, 2},  {"ESP", 166.386, 0},  {"FIM", 5.94573, 2},
      {"FRF", 6.55957, 2},  {"GRD", 340.750, 0},  {"HRK", 7.53450, 2},
      {"IEP", 0.787564, 2}, {"ITL", 1936.27, 0},  {"LTL", 3.45280, 2},
      {"LUF", 40.3399, 0},  {"LVL", 0.702804, 2}, {"MTL", 0.429300, 2},
      {"NLG", 2.20371, 2},  {"PTE", 200.482, 0},  {"SIT", 239.640, 2},
      {"SKK", 30.1260, 2}};
  for (size_t i = 0; i < sizeof rates / sizeof *rates; i++) {
    if (formula_compare_text(code.as.text, code.length, rates[i].code, 3) == 0) {
      return &rates[i];
    }
  }
  return NULL;
}

static Value run_euro(Call *call) {
  const Currency *from = euro_currency(call->args[0]);
  return from ? value_number(from->rate) : bad_number();
}

static Value run_euroconvert(Call *call) {
  const Currency *from = euro_currency(call->args[1]),
                 *to = euro_currency(call->args[2]);
  double amount = number_at(call, 0), precision = number_or(call, 4, 3);
  if (!from || !to || precision < 3 || precision != floor(precision)) {
    return bad_value();
  }
  if (from == to) {
    return value_number(amount);
  }
  double euros = amount / from->rate;
  if (given(call, 4) && from->rate != 1 && to->rate != 1) {
    euros = round_half_up(euros, precision);
  }
  double result = euros * to->rate;
  return value_number(logical_or(call, 3, false) ? result
                                                 : round_half_up(result, to->digits));
}

const FormulaFunction formula_bonds_functions[] = {
    {"ACCRINT", "nnnn|nnnb", run_accrint, NULL, false},
    {"ACCRINTM", "nnn|nn", run_accrintm, NULL, false},
    {"AMORDEGRC", "nnnnnn|n", run_amor, NULL, false},
    {"AMORLINC", "nnnnnn|n", run_amor, NULL, false},
    {"COUPDAYBS", "nnn|nb", run_coupon, NULL, false},
    {"COUPDAYS", "nnn|nb", run_coupon, NULL, false},
    {"COUPDAYSNC", "nnn|nb", run_coupon, NULL, false},
    {"COUPNCD", "nnn|nb", run_coupon, DATE_FORMAT, false},
    {"COUPNUM", "nnn|nb", run_coupon, NULL, false},
    {"COUPPCD", "nnn|nb", run_coupon, DATE_FORMAT, false},
    {"DISC", "nnnn|n", run_discount, NULL, false},
    {"INTRATE", "nnnn|n", run_discount, NULL, false},
    {"PRICEDISC", "nnnn|n", run_discount, NULL, false},
    {"RECEIVED", "nnnn|n", run_discount, NULL, false},
    {"YIELDDISC", "nnnn|n", run_discount, NULL, false},
    {"DOLLARDE", "nn", run_dollar, NULL, false},
    {"DOLLARFR", "nn", run_dollar, NULL, false},
    {"DURATION", "nnnnn|n", run_bond, NULL, false},
    {"MDURATION", "nnnnn|n", run_bond, NULL, false},
    {"EURO", "s", run_euro, NULL, false},
    {"EUROCONVERT", "nss|bn", run_euroconvert, NULL, false},
    {"FVSCHEDULE", "nr", run_fvschedule, NULL, false},
    {"G_DURATION", "nnn", run_growth, NULL, false},
    {"PDURATION", "nnn", run_growth, NULL, false},
    {"RRI", "nnn", run_growth, NULL, false},
    {"ISPMT", "nnnn", run_ispmt, NULL, false},
    {"ODDFPRICE", "nnnnnnnn|n", run_bond, NULL, false},
    {"ODDFYIELD", "nnnnnnnn|n", run_bond, NULL, false},
    {"ODDLPRICE", "nnnnnnn|n", run_odd_last, NULL, false},
    {"ODDLYIELD", "nnnnnnn|n", run_odd_last, NULL, false},
    {"PRICE", "nnnnnn|n", run_bond, NULL, false},
    {"YIELD", "nnnnnn|n", run_bond, NULL, false},
    {"PRICEMAT", "nnnnn|n", run_maturity, NULL, false},
    {"YIELDMAT", "nnnnn|n", run_maturity, NULL, false},
    {"TBILLEQ", "nnn", run_bill, NULL, false},
    {"TBILLPRICE", "nnn", run_bill, NULL, false},
    {"TBILLYIELD", "nnn", run_bill, NULL, false},
    {NULL, NULL, NULL, NULL, false}};
