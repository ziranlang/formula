#include "value.h"

#include <math.h>
#include <stdbool.h>

/* Exact decimal coefficient in base 10^7. Even the smallest binary64 value
 * fits after representing its exponent as a power of five. Limb products use
 * integers below 2^53. */
enum { LIMB_DIGITS = 7, LIMB_BASE = 10000000, LIMBS = 116, PRECISION = 15 };

static int binary_exponent(double *significand) {
  const double low = 4503599627370496.0, high = 9007199254740992.0;
  const double step = 4294967296.0;
  double value = *significand;
  int exponent = 0;
  while (value < low / step) {
    value *= step;
    exponent -= 32;
  }
  while (value >= low * step) {
    value /= step;
    exponent += 32;
  }
  while (value < low) {
    value *= 2;
    exponent--;
  }
  while (value >= high) {
    value *= 0.5;
    exponent++;
  }
  *significand = value;
  return exponent;
}

static size_t multiply(double *limbs, size_t used, double factor) {
  double carry = 0;
  for (size_t i = 0; i < used; i++) {
    double product = limbs[i] * factor + carry;
    carry = floor(product / LIMB_BASE);
    limbs[i] = product - carry * LIMB_BASE;
  }
  if (carry) {
    limbs[used++] = carry;
  }
  return used;
}

static size_t decimal_limbs(double significand, int exponent, double *limbs) {
  size_t used = 0;
  while (significand > 0) {
    double quotient = floor(significand / LIMB_BASE);
    limbs[used++] = significand - quotient * LIMB_BASE;
    significand = quotient;
  }
  while (exponent >= 20) {
    used = multiply(limbs, used, 1048576); /* 2^20 */
    exponent -= 20;
  }
  while (exponent <= -10) {
    used = multiply(limbs, used, 9765625); /* 5^10 */
    exponent += 10;
  }
  if (exponent > 0) {
    used = multiply(limbs, used, (double)(1u << exponent));
  }
  if (exponent < 0) {
    unsigned factor = 1;
    for (int i = exponent; i < 0; i++) {
      factor *= 5;
    }
    used = multiply(limbs, used, (double)factor);
  }
  return used;
}

static size_t leading_digits(const double *limbs, size_t used, unsigned scale,
                             unsigned *digits, bool *sticky) {
  size_t count = 0;
  for (size_t i = used; i > 0; i--) {
    unsigned limb = (unsigned)limbs[i - 1];
    while (scale && count <= PRECISION) {
      digits[count++] = limb / scale;
      limb %= scale;
      scale /= 10;
    }
    if (limb) {
      *sticky = true;
    }
    scale = LIMB_BASE / 10;
  }
  return count;
}

/* Retain fifteen significant digits using the guard digit, all remaining
 * digits, and the parity of the last retained digit. */
static size_t round_digits(unsigned *digits, size_t count, bool sticky, int *exponent) {
  if (count > PRECISION) {
    count = PRECISION;
    if (digits[count] > 5 ||
        (digits[count] == 5 && (sticky || (digits[count - 1] & 1)))) {
      size_t i = count;
      while (i > 0 && digits[i - 1] == 9) {
        digits[--i] = 0;
      }
      if (i > 0) {
        digits[i - 1]++;
      } else {
        digits[0] = 1;
        (*exponent)++;
      }
    }
  }
  while (count > 1 && digits[count - 1] == 0) {
    count--;
  }
  return count;
}

static zx_value format(bool negative, const unsigned *digits, size_t count,
                       int exponent) {
  char text[32];
  size_t out = 0;
  if (negative) {
    text[out++] = '-';
  }
  if (exponent < -4 || exponent >= PRECISION) {
    text[out++] = (char)('0' + digits[0]);
    if (count > 1) {
      text[out++] = '.';
    }
    for (size_t i = 1; i < count; i++) {
      text[out++] = (char)('0' + digits[i]);
    }
    text[out++] = 'e';
    text[out++] = exponent < 0 ? '-' : '+';
    unsigned magnitude = (unsigned)(exponent < 0 ? -exponent : exponent);
    if (magnitude >= 100) {
      text[out++] = (char)('0' + magnitude / 100);
    }
    text[out++] = (char)('0' + magnitude / 10 % 10);
    text[out++] = (char)('0' + magnitude % 10);
  } else if (exponent < 0) {
    text[out++] = '0';
    text[out++] = '.';
    for (int i = -1; i > exponent; i--) {
      text[out++] = '0';
    }
    for (size_t i = 0; i < count; i++) {
      text[out++] = (char)('0' + digits[i]);
    }
  } else {
    size_t point = (size_t)exponent + 1;
    size_t end = count > point ? count : point;
    for (size_t i = 0; i < end; i++) {
      if (i == point) {
        text[out++] = '.';
      }
      text[out++] = i < count ? (char)('0' + digits[i]) : '0';
    }
  }
  text[out] = 0;
  return zxv_string(text);
}

zx_value zx_formula_number_text(zx_value input) {
  double value = checked_number(
      input, "bad argument #1 to 'formula.numberText' (number expected, got ");
  if (value != value) {
    return zxv_string("nan");
  }
  if (!value) {
    return zxv_string("0");
  }
  double significand = fabs(value);
  if (significand > 1.7976931348623157e308) {
    return zxv_string(value < 0 ? "-inf" : "inf");
  }
  int binary = binary_exponent(&significand);
  double limbs[LIMBS];
  size_t used = decimal_limbs(significand, binary, limbs);
  int exponent = (int)(used - 1) * LIMB_DIGITS + (binary < 0 ? binary : 0);
  unsigned scale = 1;
  while ((double)(scale * 10) <= limbs[used - 1]) {
    scale *= 10;
    exponent++;
  }
  unsigned digits[PRECISION + 1];
  bool sticky = false;
  size_t count = leading_digits(limbs, used, scale, digits, &sticky);
  count = round_digits(digits, count, sticky, &exponent);
  return format(value < 0, digits, count, exponent);
}
