#include "functions.h"

#include "../dates.h"

/* Dates and times, OpenFormula 6.10. */

static bool date_at(const Call *call, int index, FormulaDate *date) {
  return formula_date(number_at(call, index), call->context->from_1904, date);
}

static double serial_of(const Call *call, int year, int month, int day) {
  return formula_serial(year, month, day, call->context->from_1904);
}

static Value run_date(Call *call) {
  double year = truncate(number_at(call, 0)), month = truncate(number_at(call, 1));
  double day = truncate(number_at(call, 2));
  if (year >= 0 && year < 1000) {
    year += 1900;
  }
  if (!(year >= 0 && year <= 9999 && fabs(month) < 200000 && fabs(day) < 4000000)) {
    return bad_number();
  }
  double serial = formula_loose_date(year, month, day, call->context->from_1904);
  FormulaDate date;
  return formula_date(serial, call->context->from_1904, &date) ? value_number(serial)
                                                               : bad_number();
}

static Value run_year(Call *call) {
  FormulaDate date;
  return date_at(call, 0, &date) ? value_number(date.year) : bad_number();
}

static Value run_month(Call *call) {
  FormulaDate date;
  return date_at(call, 0, &date) ? value_number(date.month) : bad_number();
}

static Value run_day(Call *call) {
  FormulaDate date;
  return date_at(call, 0, &date) ? value_number(date.day) : bad_number();
}

/* Days counted without the gap that the 29 February 1900 leaves, see dates.h. */
static double even_days(const Call *call, double serial) {
  double days = floor(serial);
  return days + (days < 60 && !call->context->from_1904);
}

/* Days since a Monday, for weekdays from 0. 1 January 1904 was a Friday. */
static double monday_based(const Call *call, double serial) {
  double days = even_days(call, serial) + (call->context->from_1904 ? 4 : 5);
  return days - floor(days / 7) * 7;
}

static Value run_weekday(Call *call) {
  double kind = floor(number_or(call, 1, 1)),
         day = monday_based(call, number_at(call, 0));
  FormulaDate date;
  if (!date_at(call, 0, &date)) {
    return bad_number();
  }
  if (kind == 1) {
    return value_number(fmod(day + 1, 7) + 1);
  }
  if (kind == 2 || kind == 3) {
    return value_number(kind == 2 ? day + 1 : day);
  }
  return kind >= 11 && kind <= 17 ? value_number(fmod(day - (kind - 11) + 7, 7) + 1)
                                  : bad_number();
}

/* ISO 8601: the week belongs to the year that holds its Thursday. */
static bool iso_week(const Call *call, double serial, double *week, double *year) {
  FormulaDate date;
  double thursday = floor(serial) - monday_based(call, serial) + 3;
  if (!formula_date(thursday, call->context->from_1904, &date)) {
    return false;
  }
  *year = date.year;
  *week = floor((thursday - serial_of(call, date.year, 1, 1)) / 7) + 1;
  return true;
}

static Value run_isoweeknum(Call *call) {
  double week, year;
  return iso_week(call, number_at(call, 0), &week, &year) ? value_number(week)
                                                          : bad_number();
}

static Value run_isoyear(Call *call) {
  double week, year;
  return iso_week(call, number_at(call, 0), &week, &year) ? value_number(year)
                                                          : bad_number();
}

static Value run_weeknum(Call *call) {
  double kind = floor(number_or(call, 1, 1));
  FormulaDate date;
  if (kind == 21 || kind == 150) {
    return run_isoweeknum(call);
  }
  /* Monday is 0. */
  double first = kind == 1                  ? 6
                 : kind == 2                ? 0
                 : kind >= 11 && kind <= 17 ? kind - 11
                                            : -1;
  if (first < 0 || !date_at(call, 0, &date)) {
    return bad_number();
  }
  double start = serial_of(call, date.year, 1, 1);
  double lead = fmod(monday_based(call, start) - first + 7, 7);
  return value_number(floor((floor(number_at(call, 0)) - start + lead) / 7) + 1);
}

static Value run_days(Call *call) {
  return value_number(even_days(call, number_at(call, 0)) -
                      even_days(call, number_at(call, 1)));
}

static bool last_of_february(const FormulaDate *date) {
  return date->month == 2 && date->day == ziran_days_in_month(date->year, 2);
}

/* Days between dates in years of twelve months with thirty days. The US way
 * treats the end of February as a 30th only for the second kind. */
typedef enum { DAYS_US, DAYS_EUROPE, DAYS_US_BONDS } DayCount;

static double days_360(FormulaDate from, FormulaDate to, DayCount way) {
  if (way == DAYS_EUROPE) {
    from.day = from.day > 30 ? 30 : from.day;
    to.day = to.day > 30 ? 30 : to.day;
  } else {
    bool from_end = last_of_february(&from);
    if (from_end && last_of_february(&to)) {
      to.day = 30;
    }
    if (way == DAYS_US_BONDS && from_end) {
      from.day = 30;
    }
    if (to.day == 31 && from.day >= 30) {
      to.day = 30;
    }
    if (from.day == 31 || (way == DAYS_US && from_end)) {
      from.day = 30;
    }
  }
  return (to.year - from.year) * 360.0 + (to.month - from.month) * 30.0 + to.day -
         from.day;
}

static Value run_days360(Call *call) {
  FormulaDate from, to;
  if (!date_at(call, 0, &from) || !date_at(call, 1, &to)) {
    return bad_number();
  }
  return value_number(
      days_360(from, to, logical_or(call, 2, false) ? DAYS_EUROPE : DAYS_US));
}

static Value run_edate(Call *call) {
  double result;
  return formula_add_months(floor(number_at(call, 0)), truncate(number_at(call, 1)),
                            call->context->from_1904, &result)
             ? value_number(result)
             : bad_number();
}

static Value run_eomonth(Call *call) {
  double result;
  FormulaDate date;
  if (!formula_add_months(floor(number_at(call, 0)), truncate(number_or(call, 1, 0)),
                          call->context->from_1904, &result) ||
      !formula_date(result, call->context->from_1904, &date)) {
    return bad_number();
  }
  return value_number(result + ziran_days_in_month(date.year, date.month) - date.day);
}

static double whole_months(const FormulaDate *from, const FormulaDate *to) {
  return (to->year - from->year) * 12.0 + to->month - from->month -
         (to->day < from->day);
}

static Value run_datedif(Call *call) {
  FormulaDate from, to;
  double start = floor(number_at(call, 0)), end = floor(number_at(call, 1));
  const Value *unit = &call->args[2];
  char first = unit->length ? (char)(unit->as.text[0] | 32) : 0;
  char second = unit->length > 1 ? (char)(unit->as.text[1] | 32) : 0;
  if (start > end || !date_at(call, 0, &from) || !date_at(call, 1, &to)) {
    return bad_number();
  }
  if (unit->length < 1 || unit->length > 2) {
    return bad_value();
  }
  double months = whole_months(&from, &to);
  if (first == 'd' && !second) {
    return value_number(end - start);
  }
  if (first == 'm' && !second) {
    return value_number(months);
  }
  if (first == 'y' && !second) {
    return value_number(floor(months / 12));
  }
  if (first == 'y' && second == 'm') {
    return value_number(fmod(months, 12));
  }
  if ((first == 'm' || first == 'y') && second == 'd') {
    /* The days left after the whole months, or years, have passed. */
    double passed = first == 'm' ? months : floor(months / 12) * 12, moved;
    if (!formula_add_months(start, passed, call->context->from_1904, &moved)) {
      return bad_number();
    }
    return value_number(end - moved);
  }
  return bad_value();
}

/* Parts of a year, OpenFormula 4.11.7. */
static Value run_yearfrac(Call *call) {
  FormulaDate from, to;
  double start = even_days(call, number_at(call, 0));
  double end = even_days(call, number_at(call, 1)),
         basis = floor(number_or(call, 2, 0));
  if (!date_at(call, 0, &from) || !date_at(call, 1, &to)) {
    return bad_number();
  }
  if (start > end) {
    FormulaDate date = from;
    double serial = start;
    from = to;
    to = date;
    start = end;
    end = serial;
  }
  if (basis == 0 || basis == 4) {
    return value_number(days_360(from, to, basis == 4 ? DAYS_EUROPE : DAYS_US_BONDS) /
                        360);
  }
  if (basis == 2 || basis == 3) {
    return value_number((end - start) / (basis == 2 ? 360 : 365));
  }
  if (basis != 1) {
    return bad_number();
  }
  bool within =
      to.year == from.year ||
      (to.year == from.year + 1 &&
       (to.month < from.month || (to.month == from.month && to.day <= from.day)));
  double length;
  if (within) {
    /* 366 days when a 29 February lies in between. */
    bool leap = false;
    for (int year = from.year; year <= to.year; year++) {
      if (ziran_days_in_month(year, 2) == 29) {
        double day = serial_of(call, year, 2, 29);
        day = even_days(call, day);
        leap = leap || (day >= start && day <= end) || from.year == to.year;
      }
    }
    length = leap ? 366 : 365;
  } else {
    length = (even_days(call, serial_of(call, to.year + 1, 1, 1)) -
              even_days(call, serial_of(call, from.year, 1, 1))) /
             (to.year - from.year + 1);
  }
  return value_number((end - start) / length);
}

/* --------------------------------------------------------------------- work days */

/* Keeps counting day by day within reason. */
static bool is_day(double serial) {
  return fabs(serial) < 4000000;
}

/* Which weekdays are free, from Monday, and the holidays in order. */
typedef struct {
  bool free[7];
  int free_days;
  Numbers holidays;
} WorkWeek;

/* The kinds of weekend: 1 to 7 two days from Saturday, 11 to 17 one from Sunday,
 * or seven digits from Monday where 1 is free. */
static int read_weekend(const Call *call, int index, WorkWeek *week) {
  memset(week->free, 0, sizeof week->free);
  week->free_days = 0;
  if (!given(call, index)) {
    week->free[5] = week->free[6] = true;
  } else if (call->args[index].kind == FORMULA_TEXT) {
    const Value *text = &call->args[index];
    if (text->length != 7) {
      return FORMULA_ERROR_VALUE;
    }
    for (int i = 0; i < 7; i++) {
      if (text->as.text[i] != '0' && text->as.text[i] != '1') {
        return FORMULA_ERROR_VALUE;
      }
      week->free[i] = text->as.text[i] == '1';
    }
  } else {
    Value value = formula_to_number(call->context, call->args[index]);
    int kind =
        is_error(value) || !(fabs(value.as.number) < 100) ? 0 : (int)value.as.number;
    if (kind >= 1 && kind <= 7) {
      week->free[(kind + 4) % 7] = week->free[(kind + 5) % 7] = true;
    } else if (kind >= 11 && kind <= 17) {
      week->free[(kind - 5) % 7] = true;
    } else {
      return FORMULA_ERROR_NUMBER;
    }
  }
  for (int i = 0; i < 7; i++) {
    week->free_days += week->free[i];
  }
  return FORMULA_ERROR_NONE;
}

typedef struct {
  Context *context;
  Numbers days;
} Holidays;

/* Text that is no date must not pass for a day without holiday. */
static bool add_holiday(void *state, const Value *value, bool direct) {
  Holidays *list = state;
  Value day = value->kind == FORMULA_LOGICAL ? bad_value()
                                             : formula_to_number(list->context, *value);
  (void)direct;
  if (is_error(day)) {
    list->days.error = day.error;
    return false;
  }
  return add_number(&list->days, day.as.number);
}

/* Keeps each holiday that falls on a working day once. */
static int read_holidays(Call *call, int index, WorkWeek *week) {
  Holidays list = {call->context, {NULL, 0, 0, 0, call->context->arena, false}};
  each_value(call, index, index + 1, add_holiday, &list);
  week->holidays = list.days;
  Numbers *days = &week->holidays;
  if (days->error) {
    return days->error;
  }
  int32_t kept = 0;
  sort_numbers(days->items, days->count);
  for (int32_t i = 0; i < days->count; i++) {
    double day = floor(days->items[i]);
    if (is_day(day) && !week->free[(int)monday_based(call, day)] &&
        (kept == 0 || days->items[kept - 1] != day)) {
      days->items[kept++] = day;
    }
  }
  days->count = kept;
  return FORMULA_ERROR_NONE;
}

/* Working days from FIRST to LAST without holidays. */
static double weekdays_between(const Call *call, const WorkWeek *week, double first,
                               double last) {
  double days = last - first + 1, weeks = floor(days / 7);
  double count = weeks * (7 - week->free_days);
  for (double day = first + weeks * 7; day <= last; day++) {
    count += !week->free[(int)monday_based(call, day)];
  }
  return count;
}

static Value count_workdays(Call *call, int weekend, int holidays) {
  WorkWeek week;
  double first = floor(number_at(call, 0)), last = floor(number_at(call, 1));
  int error = read_weekend(call, weekend, &week);
  error = error ? error : read_holidays(call, holidays, &week);
  if (error) {
    return value_error(error);
  }
  if (!is_day(first) || !is_day(last)) {
    return bad_number();
  }
  /* Excel counts backwards below zero. */
  if (first > last) {
    double other = first;
    first = last;
    last = other;
  }
  double count = weekdays_between(call, &week, first, last);
  if (first < 60 && last >= 60 && !call->context->from_1904) {
    /* The day that never was, a Wednesday in the count. */
    count -= !week.free[(int)monday_based(call, 60)];
  }
  for (int32_t i = 0; i < week.holidays.count; i++) {
    count -= week.holidays.items[i] >= first && week.holidays.items[i] <= last;
  }
  return value_number(count);
}

static Value run_networkdays(Call *call) {
  return count_workdays(call, 100, 2);
}

static Value run_networkdays_intl(Call *call) {
  return count_workdays(call, 2, 3);
}

static bool is_free(const Call *call, const WorkWeek *week, double day) {
  if (week->free[(int)monday_based(call, day)]) {
    return true;
  }
  int32_t low = 0, high = week->holidays.count - 1;
  while (low <= high) {
    int32_t middle = low + (high - low) / 2;
    if (week->holidays.items[middle] == day) {
      return true;
    }
    if (week->holidays.items[middle] < day) {
      low = middle + 1;
    } else {
      high = middle - 1;
    }
  }
  return false;
}

static Value move_workdays(Call *call, int weekend, int holidays) {
  WorkWeek week;
  double day = floor(number_at(call, 0)), count = truncate(number_at(call, 1));
  int error = read_weekend(call, weekend, &week);
  error = error ? error : read_holidays(call, holidays, &week);
  if (error) {
    return value_error(error);
  }
  double step = count < 0 ? -1 : 1, left = fabs(count);
  if (!is_day(day)) {
    return bad_number();
  }
  if (week.free_days == 7) {
    return left ? bad_value() : value_number(day);
  }
  if (!(left < 3000000)) {
    return bad_number();
  }
  if (week.holidays.count == 0) {
    /* Whole weeks move by seven days each. */
    double weeks = floor(left / (7 - week.free_days));
    if (weeks > 1) {
      day += step * (weeks - 1) * 7;
      left -= (weeks - 1) * (7 - week.free_days);
    }
  }
  while (left > 0) {
    day += step;
    left -= !is_free(call, &week, day);
  }
  FormulaDate date;
  return formula_date(day, call->context->from_1904, &date) ? value_number(day)
                                                            : bad_number();
}

static Value run_workday(Call *call) {
  return move_workdays(call, 100, 2);
}

static Value run_workday_intl(Call *call) {
  return move_workdays(call, 2, 3);
}

/* ------------------------------------------------------------------------- times */

static Value run_time(Call *call) {
  double hours = number_at(call, 0), minutes = number_at(call, 1);
  double seconds = number_at(call, 2);
  double days = hours / 24 + minutes / 1440 + seconds / 86400;
  return hours < 0 || minutes < 0 || seconds < 0 || days > FORMULA_LAST_DATE
             ? bad_number()
             : value_number(days - floor(days));
}

/* As the standard has it: 25 hours stay more than a day. */
static Value run_odf_time(Call *call) {
  return value_number(number_at(call, 0) / 24 + number_at(call, 1) / 1440 +
                      number_at(call, 2) / 86400);
}

static bool time_at(const Call *call, FormulaTime *time) {
  bool carry;
  double serial = number_at(call, 0);
  *time = formula_time(is_day(serial) ? serial : 0, 0, &carry);
  return is_day(serial);
}

static Value run_hour(Call *call) {
  FormulaTime time;
  return time_at(call, &time) ? value_number(time.hour) : bad_number();
}

static Value run_minute(Call *call) {
  FormulaTime time;
  return time_at(call, &time) ? value_number(time.minute) : bad_number();
}

static Value run_second(Call *call) {
  FormulaTime time;
  return time_at(call, &time) ? value_number(time.second) : bad_number();
}

/* A date, time or both in text. A number in a cell stays what it is. */
static Value moment(Call *call) {
  Value value = formula_to_number(call->context, call->args[0]);
  return value;
}

static Value run_datevalue(Call *call) {
  Value value = moment(call);
  return is_error(value) ? value : value_number(floor(value.as.number));
}

static Value run_timevalue(Call *call) {
  Value value = moment(call);
  return is_error(value) ? value
                         : value_number(value.as.number - floor(value.as.number));
}

static double current_moment(const Call *call) {
  const FormulaHost *host = call->context->host;
  double now = host->now ? host->now(host->state) : 0;
  return call->context->from_1904 ? now - FORMULA_DAYS_TO_1904 : now;
}

/* Without a clock there is no answer rather than a wrong date. */
static Value run_now(Call *call) {
  return call->context->host->now ? value_number(current_moment(call))
                                  : value_error(FORMULA_ERROR_MISSING);
}

static Value run_today(Call *call) {
  return call->context->host->now ? value_number(floor(current_moment(call)))
                                  : value_error(FORMULA_ERROR_MISSING);
}

static double epoch(const Call *call) {
  return call->context->from_1904 ? FORMULA_DAYS_TO_1970 - FORMULA_DAYS_TO_1904
                                  : FORMULA_DAYS_TO_1970;
}

/* Minutes that local time is ahead of UTC at a moment. */
static double zone_at(const Call *call, double serial) {
  const FormulaHost *host = call->context->host;
  return host->zone ? host->zone(host->state, serial) : 0;
}

static Value run_unix2date(Call *call) {
  double serial = number_at(call, 0) / 86400 + epoch(call);
  return value_number(serial + zone_at(call, serial) / 1440);
}

static Value run_date2unix(Call *call) {
  double serial = number_at(call, 0);
  return value_number(
      floor((serial - epoch(call) - zone_at(call, serial) / 1440) * 86400 + 0.5));
}

/* The Julian day number that starts at noon of the day. */
static Value run_date2julian(Call *call) {
  return value_number(even_days(call, number_at(call, 0)) - epoch(call) + 2440588);
}

/* Gregorian computus, Meeus, Astronomical Algorithms, chapter 8. */
static Value easter_day(Call *call) {
  double input = truncate(number_at(call, 0));
  if (input < 1583 || input > 9999) {
    return bad_number();
  }
  int year = (int)input, a = year % 19, b = year / 100, c = year % 100;
  int f = (b + 8) / 25, g = (b - f + 1) / 3;
  int h = (19 * a + b - b / 4 - g + 15) % 30,
      l = (32 + 2 * (b % 4) + 2 * (c / 4) - h - c % 4) % 7;
  int m = (a + 11 * h + 22 * l) / 451, date = h + l - 7 * m + 114;
  const char *name = call->function->name;
  int offset = !strcmp(name, "GOODFRIDAY")          ? -2
               : !strcmp(name, "ASHWEDNESDAY")      ? -46
               : !strcmp(name, "ASCENSIONTHURSDAY") ? 39
               : !strcmp(name, "PENTECOSTSUNDAY")   ? 49
                                                    : 0;
  return value_number(serial_of(call, year, date / 31, date % 31 + 1) + offset);
}

/* Dershowitz and Reingold, Calendrical Calculations, arithmetic Hebrew
 * calendar. Count lunar months and postpone the new year where required. */
static int elapsed_days(int year) {
  int months = (235 * year - 234) / 19;
  int64_t parts = 12084 + 13753LL * months;
  int days = 29 * months + (int)(parts / 25920);
  return days + (3 * (days + 1) % 7 < 3);
}

static int new_year(int year) {
  int days = elapsed_days(year);
  return days + (elapsed_days(year + 1) - days == 356   ? 2
                 : days - elapsed_days(year - 1) == 382 ? 1
                                                        : 0);
}

static void hebrew_digits(FormulaText *out, int n, bool year) {
  static const char *const letters[] = {"",  "א", "ב", "ג", "ד", "ה", "ו", "ז",
                                        "ח", "ט", "י", "כ", "ל", "מ", "נ", "ס",
                                        "ע", "פ", "צ", "ק", "ר", "ש", "ת"};
  int digits[8], count = 0;
  if (year && n >= 1000) {
    formula_append(out, letters[n / 1000], 2);
    n %= 1000;
  }
  while (n >= 400) {
    digits[count++] = 22;
    n -= 400;
  }
  if (n >= 100) {
    digits[count++] = 18 + n / 100;
    n %= 100;
  }
  if (n == 15 || n == 16) {
    digits[count++] = 9;
    n -= 9;
  }
  if (n >= 10) {
    digits[count++] = 9 + n / 10;
    n %= 10;
  }
  if (n) {
    digits[count++] = n;
  }
  for (int i = 0; i < count; i++) {
    if (i && i == count - 1) {
      formula_append(out, "״", 2);
    }
    formula_append(out, letters[digits[i]], 2);
  }
  if (count == 1) {
    formula_append(out, "׳", 2);
  }
}

static Value hebrew_date(Call *call) {
  const char *name = call->function->name;
  FormulaDate date = {0};
  if (name[0] == 'D') {
    if (!date_at(call, 0, &date)) {
      return bad_value();
    }
  } else {
    if (!given(call, 0) || !given(call, 1) || !given(call, 2)) {
      if (!call->context->host->now ||
          !formula_date(current_moment(call), call->context->from_1904, &date)) {
        return value_error(FORMULA_ERROR_MISSING);
      }
    }
    double year = truncate(number_or(call, 0, date.year)),
           month = truncate(number_or(call, 1, date.month)),
           day = truncate(number_or(call, 2, date.day));
    if (year < 1 || year > 9999 || month < 1 || month > 12 || day < 1 || day > 31) {
      return bad_value();
    }
    date = (FormulaDate){(int)year, (int)month, (int)day};
  }
  int days = (int)ziran_days_from_civil(date.year, date.month, date.day);
  if (!strcmp(name, "HDATE_JULIAN")) {
    return value_number(days + 2440588);
  }
  /* 1 Tishri 5785 was 3 October 2024. */
  int target = days - (int)ziran_days_from_civil(2024, 10, 3) + new_year(5785);
  int year = date.year + 3760;
  while (new_year(year) > target) {
    year--;
  }
  while (new_year(year + 1) <= target) {
    year++;
  }
  int length = new_year(year + 1) - new_year(year), day = target - new_year(year) + 1;
  int months[] = {30,
                  29 + (length % 10 == 5),
                  30 - (length % 10 == 3),
                  29,
                  30,
                  29,
                  30,
                  29,
                  30,
                  29,
                  30,
                  29,
                  30,
                  29};
  int month = 0;
  while (day > months[month]) {
    day -= months[month];
    month = month == 4 && length > 360 ? 12 : month == 13 ? 6 : month + 1;
  }
  if (!strcmp(name, "HDATE_MONTH")) {
    return value_number(month);
  }
  if (!strcmp(name, "HDATE_DAY")) {
    return value_number(day);
  }
  if (!strcmp(name, "HDATE_YEAR")) {
    return value_number(year);
  }
  /* Month spellings and Adar numbering checked against installed Gnumeric. */
  static const char *const english[] = {
      "Tishri", "Heshwan", "Kislev", "Tebet", "Shebat", "Adar",   "Nisan",
      "Iyar",   "Sivan",   "Tammuz", "Ab",    "Elul",   "Adar I", "Adar II"};
  static const char *const hebrew[] = {"תִּשְׁרֵי", "חֶשְׁוׇן", "כִּסְלֵו",   "טֵבֵת",   "שְׁבׇט",
                                       "אַדׇר",  "נִיסׇן", "אִיׇיר",   "סִיוׇן",  "תׇּמוּז",
                                       "אָב",   "אֱלוּל", "אַדׇר א׳", "אַדׇר ב׳"};
  FormulaText out = {0};
  out.arena = call->context->arena;
  if (strstr(name, "_HEB")) {
    hebrew_digits(&out, day, false);
    formula_append(&out, " בְּ", strlen(" בְּ"));
    formula_append(&out, hebrew[month], strlen(hebrew[month]));
    formula_append(&out, " ", 1);
    hebrew_digits(&out, year, true);
  } else {
    char buf[FORMULA_NUMBER_TEXT];
    formula_append(&out, buf, formula_number_text(day, buf));
    formula_append(&out, " ", 1);
    formula_append(&out, english[month], strlen(english[month]));
    formula_append(&out, " ", 1);
    formula_append(&out, buf, formula_number_text(year, buf));
  }
  return out.failed ? value_error(FORMULA_ERROR_MEMORY)
                    : value_text(out.text, out.length);
}

const FormulaFunction formula_date_functions[] = {
    {"EASTERSUNDAY", "n", easter_day, DATE_FORMAT, false},
    {"GOODFRIDAY", "n", easter_day, DATE_FORMAT, false},
    {"ASHWEDNESDAY", "n", easter_day, DATE_FORMAT, false},
    {"ASCENSIONTHURSDAY", "n", easter_day, DATE_FORMAT, false},
    {"PENTECOSTSUNDAY", "n", easter_day, DATE_FORMAT, false},
    {"HDATE", "|nnn", hebrew_date, NULL, true},
    {"HDATE_DAY", "|nnn", hebrew_date, NULL, true},
    {"HDATE_YEAR", "|nnn", hebrew_date, NULL, true},
    {"HDATE_MONTH", "|nnn", hebrew_date, NULL, true},
    {"HDATE_JULIAN", "|nnn", hebrew_date, NULL, true},
    {"HDATE_HEB", "|nnn", hebrew_date, NULL, true},
    {"DATE2HDATE", "n", hebrew_date, NULL, false},
    {"DATE2HDATE_HEB", "n", hebrew_date, NULL, false},
    {"DATE", "nnn", run_date, DATE_FORMAT, false},
    {"DATE2JULIAN", "n", run_date2julian, NULL, false},
    {"DATE2UNIX", "n", run_date2unix, NULL, false},
    {"DATEDIF", "nns", run_datedif, NULL, false},
    {"DATEVALUE", "v", run_datevalue, NULL, false},
    {"DAY", "n", run_day, NULL, false},
    {"DAYS", "nn", run_days, NULL, false},
    {"DAYS360", "nn|b", run_days360, NULL, false},
    {"EDATE", "nn", run_edate, DATE_FORMAT, false},
    {"EOMONTH", "n|n", run_eomonth, DATE_FORMAT, false},
    {"HOUR", "n", run_hour, NULL, false},
    {"ISOWEEKNUM", "n", run_isoweeknum, NULL, false},
    {"ISOYEAR", "n", run_isoyear, NULL, false},
    {"MINUTE", "n", run_minute, NULL, false},
    {"MONTH", "n", run_month, NULL, false},
    {"NETWORKDAYS", "nn|r", run_networkdays, NULL, false},
    {"NETWORKDAYS.INTL", "nn|vr", run_networkdays_intl, NULL, false},
    {"NOW", "", run_now, MOMENT_FORMAT, true},
    {"ODF.TIME", "nnn", run_odf_time, NULL, false},
    {"SECOND", "n", run_second, NULL, false},
    {"TIME", "nnn", run_time, NULL, false},
    {"TIMEVALUE", "v", run_timevalue, NULL, false},
    {"TODAY", "", run_today, DATE_FORMAT, true},
    {"UNIX2DATE", "n", run_unix2date, MOMENT_FORMAT, false},
    {"WEEKDAY", "n|n", run_weekday, NULL, false},
    {"WEEKNUM", "n|n", run_weeknum, NULL, false},
    {"WORKDAY", "nn|r", run_workday, DATE_FORMAT, false},
    {"WORKDAY.INTL", "nn|vr", run_workday_intl, DATE_FORMAT, false},
    {"YEAR", "n", run_year, NULL, false},
    {"YEARFRAC", "nn|n", run_yearfrac, NULL, false},
    {NULL, NULL, NULL, NULL, false}};
