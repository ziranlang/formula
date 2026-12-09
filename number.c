#include "ziran_formula.h"

#include <math.h>
#include <stdio.h>

static ZxValue number_text(ZxRuntime *r, ZxValue self, const ZxValue *args,
                           size_t count) {
  (void)self;
  double value = zx_check_number(args, count, 0, "formula.numberText");
  if (isnan(value)) {
    return zx_utf8(r, "nan");
  }
  if (isinf(value)) {
    return zx_utf8(r, value > 0 ? "inf" : "-inf");
  }
  if (value == 0) {
    return zx_utf8(r, "0");
  }
  char text[32];
  snprintf(text, sizeof text, "%.15g", value);
  return zx_utf8(r, text);
}

void zx_formula_number_register(ZxRuntime *r) {
  zx_register_native(r, "formula.numberText", number_text);
}
