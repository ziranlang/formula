#ifndef ZIRAN_FORMULA_AXIS_H
#define ZIRAN_FORMULA_AXIS_H

#include <stdbool.h>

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
