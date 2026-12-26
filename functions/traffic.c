#include "functions.h"

/* Erlang B loss formula (ITU-T E.520). Divide the normalizing sum by the
 * weight of the full state, then walk backwards. The first moment of the
 * same weights gives the idle circuits without subtracting probabilities
 * close to one. */
static double erlang(double load, int circuits, bool idle) {
  if (load == 0) {
    return idle ? circuits : 0;
  }
  double weight = 1, sum = 1, unused = 0;
  for (int i = 0; i < circuits; i++) {
    weight *= (circuits - i) / load;
    if (weight > 1e200) {
      if (!idle) {
        return exp(circuits * log(load) - load - log_gamma(circuits + 1.));
      }
      /* Blocking is negligible here. */
      return circuits - load;
    }
    sum += weight;
    unused += (i + 1) * weight;
    if (weight * (i + 1) < 1e-17 * sum && circuits - i < load) {
      break;
    }
  }
  return idle ? unused / sum : 1 / sum;
}

static Value traffic(Call *c) {
  const char *name = c->function->name;
  double x = number_at(c, 0), y = number_at(c, 1);
  if (x < 0 || y < 0) {
    return bad_value();
  }
  if (name[0] == 'D') {
    if (!y || y > 1) {
      return bad_value();
    }
    int lo = 0, hi = 1;
    while (erlang(x, hi, false) > y) {
      if (hi > 1073741823) {
        return bad_number();
      }
      hi *= 2;
    }
    while (hi - lo > 1) {
      int mid = lo + (hi - lo) / 2;
      if (erlang(x, mid, false) > y) {
        lo = mid;
      } else {
        hi = mid;
      }
    }
    return value_number(hi);
  }
  bool carried = name[3] == 'T';
  double count = carried || name[0] == 'P' ? y : x;
  if (count < 1 || count > 2147483647) {
    return bad_value();
  }
  int n = (int)count;
  if (name[0] == 'P') {
    return value_number(erlang(x, n, false));
  }
  if (carried ? x >= n : y <= 0 || y >= 1) {
    return bad_value();
  }
  if (carried && x == 0) {
    return value_number(0);
  }
  /* Carried load is A(1-B). Near capacity compare the mean idle count
   * instead, to retain precision in the inverse. */
  double lo = 0, hi = carried ? x * (1 + 1 / (n - x)) : n / (1 - y);
  for (int i = 0; i < 1100; i++) {
    double mid = (lo + hi) / 2;
    if (mid == lo || mid == hi) {
      break;
    }
    bool below = !carried     ? erlang(mid, n, false) < y
                 : x > n * .5 ? erlang(mid, n, true) > n - x
                              : mid * (1 - erlang(mid, n, false)) < x;
    if (below) {
      lo = mid;
    } else {
      hi = mid;
    }
  }
  return value_number((lo + hi) / 2);
}

const FormulaFunction formula_traffic_functions[] = {
    {"PROBBLOCK", "nn", traffic, NULL, false},
    {"DIMCIRC", "nn", traffic, NULL, false},
    {"OFFCAP", "nn", traffic, NULL, false},
    {"OFFTRAF", "nn", traffic, NULL, false},
    {NULL, NULL, NULL, NULL, false}};
