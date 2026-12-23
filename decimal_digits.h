#ifndef ZIRAN_FORMULA_DECIMAL_DIGITS_H
#define ZIRAN_FORMULA_DECIMAL_DIGITS_H

/* A number as the decimal digits people see: 0.d1d2... times ten to the power of
 * POINT. Rounding works on them, so 1.005 with two places is 1.01 although the
 * stored number lies a little below. */

#include "../math/decimal.h"
#include "../math/digits.h"

enum { FORMULA_DIGITS = 15 };

typedef struct {
  char digits[20];
  int count, point;
} FormulaDecimal;

typedef enum { FORMULA_HALF_UP, FORMULA_UP, FORMULA_DOWN } FormulaRounding;

/* The shortest digits of a size of at least zero. */
static inline FormulaDecimal formula_decimal(double size) {
  FormulaDecimal decimal = {{0}, 0, 0};
  if (size > 0) {
    decimal.count = ziran_shortest_digits(size, decimal.digits, &decimal.point);
  }
  return decimal;
}

static inline int formula_digit(const FormulaDecimal *decimal, int index) {
  return index >= 0 && index < decimal->count ? decimal->digits[index] - '0' : 0;
}

/* Keeps PLACES digits after the point, before it when negative. */
static inline void formula_round_places(FormulaDecimal *decimal, int places,
                                        FormulaRounding rounding) {
  int keep = decimal->point + places;
  if (decimal->count == 0 || keep >= decimal->count) {
    return;
  }
  bool up = rounding == FORMULA_UP ||
            (rounding == FORMULA_HALF_UP && formula_digit(decimal, keep) >= 5);
  decimal->count = keep > 0 ? keep : 0;
  if (up) {
    int at = decimal->count - 1;
    while (at >= 0 && decimal->digits[at] == '9') {
      at--;
    }
    if (at >= 0) {
      decimal->digits[at]++;
      decimal->count = at + 1;
    } else {
      /* 9.99 becomes 10 and 0.004 rounded up to two places 0.01. */
      decimal->point = keep > 0 ? decimal->point + 1 : 1 - places;
      decimal->digits[0] = '1';
      decimal->count = 1;
    }
  }
  while (decimal->count > 0 && decimal->digits[decimal->count - 1] == '0') {
    decimal->count--;
  }
}

/* Drops the noise that calculating leaves after the fifteenth digit. */
static inline void formula_settle(FormulaDecimal *decimal) {
  if (decimal->count > FORMULA_DIGITS) {
    formula_round_places(decimal, FORMULA_DIGITS - decimal->point, FORMULA_HALF_UP);
  }
}

static inline double formula_decimal_value(const FormulaDecimal *decimal) {
  return decimal->count ? ziran_decimal(decimal->digits, (size_t)decimal->count,
                                        (int64_t)decimal->point - decimal->count)
                        : 0;
}

#endif
