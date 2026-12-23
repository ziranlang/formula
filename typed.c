#include "internal.h"

#include "../math/decimal.h"
#include "dates.h"

/* Turns typed text into a value and the number format it implies: 5% is 0.05
 * shown as a percentage, 2024-01-02 is a date. A leading apostrophe keeps text
 * as text. Numbers use a decimal point and commas between groups of three. */

typedef struct {
  const char *text;
  size_t length;
} Span;

static bool is_digit(char letter) {
  return letter >= '0' && letter <= '9';
}

static bool is_letter(char letter) {
  return (letter >= 'a' && letter <= 'z') || (letter >= 'A' && letter <= 'Z');
}

static bool is_space(char letter) {
  return letter == ' ' || (letter >= '\t' && letter <= '\r');
}

static Span trim(Span span) {
  while (span.length && is_space(span.text[0])) {
    span.text++;
    span.length--;
  }
  while (span.length && is_space(span.text[span.length - 1])) {
    span.length--;
  }
  return span;
}

static Span rest_of(Span span, size_t from) {
  Span rest = {span.text + from, span.length - from};
  return rest;
}

static bool starts(Span span, const char *prefix) {
  size_t length = strlen(prefix);
  return span.length >= length && memcmp(span.text, prefix, length) == 0;
}

/* A plain number with an optional sign, fraction and exponent, or one with
 * commas between groups of three. DECIMALS gets the digits after the point. */
static bool plain_number(Span span, double *value, int *decimals) {
  char digits[400];
  size_t count = 0, at = 0, whole = 0, group = 0;
  int64_t exponent = 0;
  bool negative = false, grouped = false, point = false, any = false;
  *decimals = 0;
  if (at < span.length && (span.text[at] == '-' || span.text[at] == '+')) {
    negative = span.text[at++] == '-';
    while (at < span.length && is_space(span.text[at])) {
      at++;
    }
  }
  for (; at < span.length; at++) {
    char letter = span.text[at];
    if (is_digit(letter)) {
      any = true;
      if (count < sizeof digits) {
        digits[count++] = letter;
        exponent -= point;
      } else {
        exponent += !point;
      }
      if (point) {
        (*decimals)++;
      } else {
        whole++;
        group++;
      }
    } else if (letter == ',' && !point && any && (grouped ? group == 3 : whole <= 3)) {
      grouped = true;
      group = 0;
    } else if (letter == '.' && !point) {
      if (grouped && group != 3) {
        return false;
      }
      point = true;
    } else {
      break;
    }
  }
  if (!any || (grouped && group != 3)) {
    return false;
  }
  if (at < span.length && (span.text[at] == 'e' || span.text[at] == 'E') && !grouped) {
    bool down = false;
    int written = 0, digits_seen = 0;
    if (++at < span.length && (span.text[at] == '-' || span.text[at] == '+')) {
      down = span.text[at++] == '-';
    }
    for (; at < span.length && is_digit(span.text[at]); at++) {
      if (++digits_seen > 4) {
        return false;
      }
      written = written * 10 + span.text[at] - '0';
    }
    if (!digits_seen) {
      return false;
    }
    exponent += down ? -written : written;
  }
  if (at != span.length) {
    return false;
  }
  *value = ziran_decimal(digits, count, exponent);
  if (negative && *value != 0) {
    *value = -*value;
  }
  return is_finite(*value);
}

/* Reads up to LIMIT digits and moves past them. */
static int read_digits(Span span, size_t *at, int limit, int *count) {
  int value = 0;
  *count = 0;
  while (*at < span.length && *count < limit && is_digit(span.text[*at])) {
    value = value * 10 + span.text[(*at)++] - '0';
    (*count)++;
  }
  return value;
}

static int full_year(int year, int digits, const FormulaCalendar *calendar) {
  if (digits == 0) {
    return calendar->year;
  }
  return digits > 2 ? year : year < 30 ? 2000 + year : 1900 + year;
}

static bool date_serial(int year, int month, int day, const FormulaCalendar *calendar,
                        double *serial) {
  if (year < 1900 || year > 9999 || month < 1 || month > 12 || day < 1 ||
      day > ziran_days_in_month(year, month)) {
    return false;
  }
  *serial = formula_serial(year, month, day, calendar->from_1904);
  return true;
}

/* A month's name or its first three letters, one to twelve or zero. */
static int read_month(Span span, size_t *at) {
  size_t start = *at;
  while (*at < span.length && is_letter(span.text[*at])) {
    (*at)++;
  }
  size_t length = *at - start;
  for (int month = 0; month < 12; month++) {
    const char *name = formula_months[month];
    size_t full = strlen(name);
    if (length != 3 && length != full) {
      continue;
    }
    size_t same = 0;
    while (same < length && (span.text[start + same] | 32) == (name[same] | 32)) {
      same++;
    }
    if (same == length) {
      if (*at < span.length && span.text[*at] == '.') {
        (*at)++;
      }
      return month + 1;
    }
  }
  return 0;
}

static bool skip_marks(Span span, size_t *at, const char *marks) {
  size_t start = *at;
  while (*at < span.length && strchr(marks, span.text[*at])) {
    (*at)++;
  }
  return *at > start;
}

/* The rest of a date: nothing, or marks and a year of two or four digits. */
static bool read_year(Span span, size_t *at, const char *marks,
                      const FormulaCalendar *calendar, int *year) {
  int digits = 0;
  *year = calendar->year;
  if (*at == span.length) {
    return true;
  }
  if (!skip_marks(span, at, marks)) {
    return false;
  }
  int written = read_digits(span, at, 4, &digits);
  *year = full_year(written, digits, calendar);
  return (digits == 2 || digits == 4) && *at == span.length;
}

/* Dates as 2024-01-31, 1/31/2024, 31-Jan-2024, Jan 31, 2024 and, for the first day of a
 * month, 2024-01, 1/2024 and Jan 2024. Without a year they fall in the current one.
 * FORMAT gets the way it was written. */
static bool read_date(Span span, const FormulaCalendar *calendar, double *serial,
                      const char **format) {
  size_t at = 0;
  int count, year;
  if (!span.length) {
    return false;
  }
  if (is_letter(span.text[0])) {
    int month = read_month(span, &at);
    if (!month || !skip_marks(span, &at, "- ")) {
      return false;
    }
    int number = read_digits(span, &at, 4, &count);
    if (count == 4) {
      *format = "mmm yyyy";
      return at == span.length && date_serial(number, month, 1, calendar, serial);
    }
    *format = "mmm d, yyyy";
    return (count == 1 || count == 2) && read_year(span, &at, "-, ", calendar, &year) &&
           date_serial(year, month, number, calendar, serial);
  }
  int first = read_digits(span, &at, 4, &count);
  if (count == 0 || count == 3 || at == span.length) {
    return false;
  }
  char mark = span.text[at];
  if (count == 4) {
    if (mark != '-' && mark != '/') {
      return false;
    }
    at++;
    int month = read_digits(span, &at, 2, &count);
    if (!count) {
      return false;
    }
    if (at == span.length) {
      *format = mark == '-' ? "yyyy-mm" : "yyyy/mm";
      return date_serial(first, month, 1, calendar, serial);
    }
    if (span.text[at++] != mark) {
      return false;
    }
    int day = read_digits(span, &at, 2, &count);
    *format = mark == '-' ? "yyyy-mm-dd" : "yyyy/mm/dd";
    return count && at == span.length &&
           date_serial(first, month, day, calendar, serial);
  }
  if (mark == '/') {
    at++;
    int day = read_digits(span, &at, 4, &count);
    if (count == 4 && at == span.length) {
      *format = "m/yyyy";
      return date_serial(day, first, 1, calendar, serial);
    }
    *format = "m/d/yyyy";
    return (count == 1 || count == 2) && read_year(span, &at, "/", calendar, &year) &&
           date_serial(year, first, day, calendar, serial);
  }
  if (!skip_marks(span, &at, "- ")) {
    return false;
  }
  int month = read_month(span, &at);
  *format = "d-mmm-yyyy";
  return month && read_year(span, &at, "-, ", calendar, &year) &&
         date_serial(year, month, first, calendar, serial);
}

/* A time as 12:30, 12:30:15.5, 1:30 PM, a duration such as 25:00 or minutes and seconds
 * such as 10:30.5. */
static bool read_time(Span span, FormulaTyped *typed) {
  size_t at = 0;
  int count, decimals = 0;
  int hour = read_digits(span, &at, 4, &count);
  if (!count || at == span.length || span.text[at++] != ':') {
    return false;
  }
  int minute = read_digits(span, &at, 2, &count);
  if (!count) {
    return false;
  }
  double second = 0;
  bool seconds = at < span.length && span.text[at] == ':';
  bool only_minutes = at < span.length && span.text[at] == '.';
  if (only_minutes) {
    second = minute;
    minute = hour;
    hour = 0;
  }
  if (seconds || only_minutes) {
    if (seconds) {
      at++;
      second = read_digits(span, &at, 2, &count);
    }
    if (!count) {
      return false;
    }
    if (at < span.length && span.text[at] == '.') {
      double unit = 1;
      for (at++; at < span.length && is_digit(span.text[at]); at++) {
        unit /= 10;
        second += (span.text[at] - '0') * unit;
        decimals++;
      }
      if (!decimals || decimals > 9) {
        return false;
      }
    }
  }
  Span rest = trim(rest_of(span, at));
  int half = 0;
  if (rest.length == 2 && (rest.text[1] | 32) == 'm') {
    half = (rest.text[0] | 32) == 'a' ? 1 : (rest.text[0] | 32) == 'p' ? 2 : 0;
  }
  if ((rest.length && (!half || only_minutes)) || minute > 59 || second >= 60 ||
      (half && (hour < 1 || hour > 12))) {
    return false;
  }
  if (half) {
    hour = hour % 12 + (half == 2 ? 12 : 0);
  }
  typed->value = (hour * 3600.0 + minute * 60.0 + second) / 86400;
  const char *format = hour > 23      ? (seconds ? "[h]:mm:ss" : "[h]:mm")
                       : half         ? (seconds ? "h:mm:ss AM/PM" : "h:mm AM/PM")
                       : only_minutes ? "mm:ss"
                       : seconds      ? "h:mm:ss"
                                      : "h:mm";
  strcpy(typed->format, format);
  if (decimals && hour <= 23 && !half) {
    size_t length = strlen(typed->format);
    typed->format[length++] = '.';
    for (int i = 0; i < decimals; i++) {
      typed->format[length++] = '0';
    }
    typed->format[length] = 0;
  }
  return true;
}

static bool read_moment(Span span, const FormulaCalendar *calendar,
                        FormulaTyped *typed) {
  const char *format;
  if (read_date(span, calendar, &typed->value, &format)) {
    strcpy(typed->format, format);
    return true;
  }
  /* A date and a time with a space or "T" between them. */
  const char *colon = memchr(span.text, ':', span.length);
  if (!colon) {
    return false;
  }
  size_t split = (size_t)(colon - span.text);
  while (split && is_digit(span.text[split - 1])) {
    split--;
  }
  size_t end = split;
  while (end && (is_space(span.text[end - 1]) || span.text[end - 1] == 'T')) {
    end--;
  }
  if (split && end < split) {
    Span date = {span.text, end};
    double day;
    if (!read_date(date, calendar, &day, &format) ||
        !read_time(rest_of(span, split), typed) || typed->value >= 1) {
      return false;
    }
    typed->value += day;
    char time[24];
    strcpy(time, typed->format);
    strcpy(typed->format, format);
    strcat(typed->format, *format == 'y' && time[0] == 'h' ? " h" : " ");
    strcat(typed->format, time);
    return true;
  }
  return read_time(span, typed);
}

static const char *const currencies[] = {"$", "€", "£", "¥", "₲", "₿"};

static bool read_money(Span span, FormulaTyped *typed) {
  for (size_t i = 0; i < sizeof currencies / sizeof *currencies; i++) {
    const char *symbol = currencies[i];
    size_t size = strlen(symbol), at = 0;
    while (at + size <= span.length && memcmp(span.text + at, symbol, size) != 0) {
      at++;
    }
    if (at + size > span.length) {
      continue;
    }
    bool after = at > 0 && at + size == span.length;
    bool signed_before = at == 1 && (span.text[0] == '-' || span.text[0] == '+');
    if (at > 0 && !after && !signed_before) {
      return false;
    }
    Span digits = after ? trim((Span){span.text, at}) : trim(rest_of(span, at + size));
    int decimals;
    if (!plain_number(digits, &typed->value, &decimals)) {
      return false;
    }
    if (signed_before) {
      if (!is_digit(digits.text[0]) && digits.text[0] != '.') {
        return false;
      }
      typed->value = span.text[0] == '-' ? -typed->value : typed->value;
    }
    bool dollar = !after && size == 1;
    char *out = typed->format;
    if (!after) {
      strcpy(out, dollar ? "" : "\"");
      strcat(out, symbol);
      strcat(out, dollar ? "" : "\"");
    } else {
      out[0] = 0;
    }
    strcat(out, decimals ? "#,##0.00" : "#,##0");
    if (after) {
      strcat(out, " \"");
      strcat(out, symbol);
      strcat(out, "\"");
    }
    return true;
  }
  return false;
}

/* A whole number and a fraction, as in 1 1/2. */
static bool read_fraction(Span span, FormulaTyped *typed) {
  size_t at = 0;
  int count, digits;
  bool negative = false;
  if (span.length && (span.text[0] == '-' || span.text[0] == '+')) {
    negative = span.text[at++] == '-';
  }
  int whole = read_digits(span, &at, 9, &count);
  if (!count || at == span.length || span.text[at++] != ' ') {
    return false;
  }
  int above = read_digits(span, &at, 5, &count);
  if (!count || at == span.length || span.text[at++] != '/') {
    return false;
  }
  int below = read_digits(span, &at, 5, &digits);
  if (!digits || at != span.length || below == 0) {
    return false;
  }
  typed->value = whole + (double)above / below;
  if (negative) {
    typed->value = -typed->value;
  }
  char *out = typed->format;
  *out++ = '#';
  *out++ = ' ';
  for (int side = 0; side < 2; side++) {
    for (int i = 0; i < digits; i++) {
      *out++ = '?';
    }
    *out++ = side ? 0 : '/';
  }
  return true;
}

bool formula_read_number(const char *text, size_t length, FormulaCalendar calendar,
                         FormulaTyped *typed) {
  Span span = trim((Span){text, length});
  int decimals;
  typed->format[0] = 0;
  if (!span.length || span.length > 330) {
    return false;
  }
  if (plain_number(span, &typed->value, &decimals)) {
    return true;
  }
  char last = span.text[span.length - 1];
  if (last == '%') {
    if (!plain_number(trim((Span){span.text, span.length - 1}), &typed->value,
                      &decimals)) {
      return false;
    }
    typed->value /= 100;
    strcpy(typed->format, decimals ? "0.00%" : "0%");
    return true;
  }
  if (span.text[0] == '(' && last == ')') {
    Span inner = trim((Span){span.text + 1, span.length - 2});
    if (!inner.length || inner.text[0] == '-' || inner.text[0] == '+' ||
        !(plain_number(inner, &typed->value, &decimals) || read_money(inner, typed)) ||
        typed->value < 0) {
      return false;
    }
    typed->value = -typed->value;
    return true;
  }
  return read_fraction(span, typed) || read_money(span, typed) ||
         read_moment(span, &calendar, typed);
}

Value formula_read_typed(const char *text, size_t length, FormulaCalendar calendar,
                         char format[48]) {
  FormulaTyped typed;
  Span span = trim((Span){text, length});
  format[0] = 0;
  if (length && text[0] == '\'') {
    return value_text(text + 1, length - 1);
  }
  if (formula_read_number(text, length, calendar, &typed)) {
    strcpy(format, typed.format);
    return value_number(typed.value);
  }
  if (span.length == 4 || span.length == 5) {
    Value logical = formula_to_logical(value_text(span.text, span.length));
    if (logical.kind == FORMULA_LOGICAL) {
      return logical;
    }
  }
  if (starts(span, "#")) {
    int error = formula_error_from(span.text, span.length);
    if (error) {
      return value_error(error);
    }
  }
  return value_text(text, length);
}
