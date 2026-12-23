#ifndef ZIRAN_FORMULA_AXIS_H
#define ZIRAN_FORMULA_AXIS_H

#include <stdbool.h>
#include <string.h>

/* Only interchangeable arguments may be removed. In particular, never
   slide an IF branch, lookup key, criterion or paired range into another slot. */
enum FormulaInput { REQUIRED_INPUT, SUM_INPUT, LIST_INPUT, COUNT_INPUT };

static inline enum FormulaInput formula_input_kind(const char *name) {
  if (!strcmp(name, "sum")) {
    return SUM_INPUT;
  }
  if (!strcmp(name, "count") || !strcmp(name, "counta")) {
    return COUNT_INPUT;
  }
  static const char *const lists[] = {
      "average", "averagea",    "min",       "max",     "mina",    "maxa",   "median",
      "mode",    "mode.sngl",   "mode.mult", "product", "sumsq",   "stdev",  "stdeva",
      "stdevp",  "stdevpa",     "stdev.s",   "stdev.p", "var",     "vara",   "varp",
      "varpa",   "var.s",       "var.p",     "geomean", "harmean", "avedev", "devsq",
      "kurt",    "skew",        "skew.p",    "gcd",     "lcm",     "and",    "or",
      "xor",     "concatenate", "concat"};
  for (unsigned i = 0; i < sizeof lists / sizeof lists[0]; ++i) {
    if (!strcmp(name, lists[i])) {
      return LIST_INPUT;
    }
  }
  return REQUIRED_INPUT;
}

/* Zero-based sheet coordinates. Positive counts insert before start, negative
   counts remove -count positions from start. A removed coordinate maps to -1. */
static inline int formula_shift_index(int index, int start, int count) {
  if (index < start) {
    return index;
  }
  return index + count < start ? -1 : index + count;
}

/* Clip a partially deleted interval to its survivors, preserving direction. */
static inline bool formula_shift_interval(int *first, int *last, int start, int count) {
  bool reversed = *first > *last;
  int a = formula_shift_index(*first, start, count);
  int b = formula_shift_index(*last, start, count);
  if (a == -1 && b == -1) {
    return false;
  }
  *first = a == -1 ? start - reversed : a;
  *last = b == -1 ? start - !reversed : b;
  return true;
}

#endif
