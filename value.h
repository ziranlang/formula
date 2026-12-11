#ifndef ZIRAN_FORMULA_VALUE_H
#define ZIRAN_FORMULA_VALUE_H

#include <stddef.h>
#include <ziran_value.h>

static double checked_number(zx_value value, const char *prefix) {
  if (!zxv_is_number(value)) {
    zx_value type = zxv_typeof(value);
    if (zxv_equal(value, zxv_undefined()) || zxv_equal(value, zxv_null())) {
      type = zxv_string("nil");
    } else if (zxv_equal(type, zxv_string("object"))) {
      type = zxv_string("table");
    }
    zxv_throw(zxv_concat(zxv_concat(zxv_string(prefix), type), zxv_char(')')));
  }
  return zxv_as_number(value);
}

static zx_value text_slice(zx_value text, size_t start, size_t end) {
  return zxv_method2(text, "slice", zxv_number((double)start), zxv_number((double)end));
}

#endif
