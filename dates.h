#ifndef ZIRAN_FORMULA_DATES_H
#define ZIRAN_FORMULA_DATES_H

/* Spreadsheet dates: days counted from 1 on 1 January 1900, with the 29 February
 * 1900 that never was as day 60, as every spreadsheet file carries them. A
 * document can count from 1 January 1904 instead. */

#include "../time/gregorian.h"
#include <math.h>
#include <stdbool.h>

enum {
  FORMULA_DAYS_TO_1970 = 25569,
  FORMULA_DAYS_TO_1904 = 1462,
  FORMULA_LAST_DATE = 2958465,
  FORMULA_FIRST_YEAR = 100
};

typedef struct {
  int year, month, day;
} FormulaDate;

typedef struct {
  int hour, minute;
  double second;
} FormulaTime;

static const char *const formula_months[] = {
    "January", "February", "March",     "April",   "May",      "June",
    "July",    "August",   "September", "October", "November", "December"};
/* From Sunday, as number formats count weekdays. */
static const char *const formula_days[] = {"Sunday",   "Monday", "Tuesday", "Wednesday",
                                           "Thursday", "Friday", "Saturday"};

static inline double formula_serial(int year, int month, int day, bool from_1904) {
  double serial = ziran_days_from_civil(year, month, day) + FORMULA_DAYS_TO_1970;
  if (from_1904) {
    return serial - FORMULA_DAYS_TO_1904;
  }
  /* Before March 1900 the count runs one lower because of the extra day. */
  return serial <= 60 ? serial - 1 : serial;
}

static inline bool formula_date(double serial, bool from_1904, FormulaDate *date) {
  double whole = floor(serial);
  if (from_1904) {
    whole += FORMULA_DAYS_TO_1904;
  } else if (whole == 60) {
    *date = (FormulaDate){1900, 2, 29};
    return true;
  } else if (whole < 60) {
    whole += 1;
  }
  if (!(whole <= FORMULA_LAST_DATE && whole > -650000)) {
    return false;
  }
  double year;
  int month, day;
  ziran_civil_from_days(whole - FORMULA_DAYS_TO_1970, &year, &month, &day);
  *date = (FormulaDate){(int)year, month, day};
  return true;
}

/* A date whose month or day may run past its range, as DATE(2024,14,-3). The day
 * that never was does not count. */
static inline double formula_loose_date(double year, double month, double day,
                                        bool from_1904) {
  double months = year * 12 + month - 1, whole = floor(months / 12);
  double days =
      ziran_days_from_civil(whole, (int)(months - whole * 12) + 1, 1) + day - 1;
  double serial = days + FORMULA_DAYS_TO_1970;
  if (from_1904) {
    return serial - FORMULA_DAYS_TO_1904;
  }
  return serial <= 60 ? serial - 1 : serial;
}

static inline bool formula_add_months(double serial, double months, bool from_1904,
                                      double *result) {
  FormulaDate date;
  if (!formula_date(serial, from_1904, &date) || !(fabs(months) < 200000)) {
    return false;
  }
  double total = date.year * 12.0 + date.month - 1 + months;
  int year = (int)floor(total / 12), month = (int)(total - year * 12.0) + 1;
  if (year < FORMULA_FIRST_YEAR || year > 9999) {
    return false;
  }
  int last = ziran_days_in_month(year, month);
  *result = formula_serial(year, month, date.day < last ? date.day : last, from_1904);
  return true;
}

/* 0 for Monday to 6 for Sunday. */
static inline int formula_weekday(const FormulaDate *date) {
  /* 1 January 1970 was a Thursday. */
  double days = ziran_days_from_civil(date->year, date->month, date->day) + 3;
  return (int)(days - floor(days / 7) * 7);
}

/* The time of day in whole units of 10^-DIGITS seconds, so that 12:30 never
 * reads as 12:29:59. CARRY is set when that reaches midnight. */
static inline FormulaTime formula_time(double serial, int digits, bool *carry) {
  double unit = pow(10, digits);
  double ticks = floor((serial - floor(serial)) * 86400 * unit + 0.5);
  *carry = ticks >= 86400 * unit;
  double seconds = *carry ? 0 : floor(ticks / unit);
  double rest = *carry ? 0 : (ticks - seconds * unit) / unit;
  int whole = (int)seconds;
  FormulaTime time = {whole / 3600, whole / 60 % 60, whole % 60 + rest};
  return time;
}

#endif
