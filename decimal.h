#ifndef ZIRAN_FORMULA_DECIMAL_H
#define ZIRAN_FORMULA_DECIMAL_H

#include <stdbool.h>
#include <stddef.h>

/* Plain decimal display patterns. The caller owns the output buffer. */
static inline bool formula_decimal_pattern(char *out, size_t capacity, int integers,
                                           int minimum, int maximum, bool grouped) {
  if (integers < 1 || minimum < 0 || maximum < minimum || !out) {
    return false;
  }
  size_t overhead = (grouped ? 4 : 0) + (maximum ? 1 : 0) + 1;
  if (capacity < overhead || (size_t)integers > capacity - overhead ||
      (size_t)maximum > capacity - overhead - integers) {
    return false;
  }
  if (grouped) {
    *out++ = '#';
    *out++ = ',';
    *out++ = '#';
    *out++ = '#';
  }
  for (int i = 0; i < integers; i++) {
    *out++ = '0';
  }
  if (maximum) {
    *out++ = '.';
  }
  for (int i = 0; i < maximum; i++) {
    *out++ = i < minimum ? '0' : '#';
  }
  *out = 0;
  return true;
}

/* Count mandatory and total fractional placeholders. Reject complex formats
   (currency, dates, sections, quoted literals) so the caller can leave them intact. */
static inline bool formula_decimal_places(const char *pattern, int limit, int *minimum,
                                          int *maximum) {
  if (!pattern || !minimum || !maximum || limit < 0) {
    return false;
  }
  int required = 0, total = 0;
  bool point = false;
  for (; *pattern; pattern++) {
    char c = *pattern;
    if (c == '.' && !point) {
      point = true;
    } else if (c == '0' || c == '#') {
      if (point) {
        if (total == limit) {
          return false;
        }
        total++;
        required += c == '0';
      }
    } else if (c != ',' || point) {
      return false;
    }
  }
  if (!point || !total) {
    return false;
  }
  *minimum = required;
  *maximum = total;
  return true;
}

#endif
