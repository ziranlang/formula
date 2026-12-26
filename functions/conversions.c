#include "functions.h"

/* OpenFormula BASE and DECIMAL. Repeated division gives the digits in reverse
 * order. Excel BASE and DECIMAL limit the requested length to 255. */
static Value digits_of(Call *call, uint64_t number, unsigned radix, int width,
                       bool exact) {
  char buffer[255];
  size_t at = sizeof buffer;
  do {
    buffer[--at] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ"[number % radix];
    number /= radix;
  } while (number);
  if (exact && sizeof buffer - at > (size_t)width) {
    return bad_number();
  }
  while (sizeof buffer - at < (size_t)width) {
    buffer[--at] = '0';
  }
  return formula_copy_text(call->context->arena, buffer + at, sizeof buffer - at);
}

static Value run_base(Call *call) {
  double n = truncate(number_at(call, 0)), radix = truncate(number_at(call, 1));
  double width = truncate(number_or(call, 2, 0));
  if (n < 0 || n >= 0x1p53 || radix < 2 || radix > 36 || width < 0 || width > 255) {
    return bad_number();
  }
  return digits_of(call, (uint64_t)n, (unsigned)radix, (int)width, false);
}

static double read_digits(Value text, int radix) {
  double n = 0;
  for (size_t i = 0; i < text.length; i++) {
    unsigned char c = text.as.text[i];
    int digit = c >= '0' && c <= '9'   ? c - '0'
                : c >= 'a' && c <= 'z' ? c - 'a' + 10
                : c >= 'A' && c <= 'Z' ? c - 'A' + 10
                                       : 36;
    if (digit >= radix) {
      return -1;
    }
    n = n * radix + digit;
  }
  return n;
}

static Value run_decimal(Call *call) {
  int radix = choice_or(call, 1, 0);
  Value text = call->args[0];
  if (radix < 2 || radix > 36 || text.length > 255) {
    return bad_number();
  }
  double n = read_digits(text, radix);
  return n < 0 || !is_finite(n) ? bad_number() : value_number(n);
}

/* Microsoft Excel BIN2*, OCT2*, HEX2* and DEC2* functions. Ten digits
 * encode signed two's complement in 10, 30 or 40 bits respectively. */
static double modulus(int radix) {
  return radix == 2 ? 0x1p10 : radix == 8 ? 0x1p30 : 0x1p40;
}

static Value convert_integer(Call *call, int from, int to) {
  double n;
  if (from == 10) {
    n = truncate(number_at(call, 0));
  } else {
    Value text = call->args[0];
    if (text.length > 10) {
      return bad_number();
    }
    n = read_digits(text, from);
    if (n < 0) {
      return bad_number();
    }
    if (n >= modulus(from) / 2) {
      n -= modulus(from);
    }
  }
  if (to == 10) {
    return value_number(n);
  }
  double limit = modulus(to) / 2;
  if (n < -limit || n >= limit) {
    return bad_number();
  }
  bool exact = given(call, 1);
  int width = choice_or(call, 1, 0);
  if (exact && (width < 1 || width > 10)) {
    return bad_number();
  }
  if (n < 0) {
    n += modulus(to);
    width = 10;
  }
  return digits_of(call, (uint64_t)n, (unsigned)to, width, exact);
}

#define CONVERSION(name, from, to)                                                     \
  static Value name(Call *call) {                                                      \
    return convert_integer(call, from, to);                                            \
  }
CONVERSION(run_bin2dec, 2, 10)
CONVERSION(run_bin2hex, 2, 16)
CONVERSION(run_bin2oct, 2, 8)
CONVERSION(run_dec2bin, 10, 2)
CONVERSION(run_dec2hex, 10, 16)
CONVERSION(run_dec2oct, 10, 8)
CONVERSION(run_hex2bin, 16, 2)
CONVERSION(run_hex2dec, 16, 10)
CONVERSION(run_hex2oct, 16, 8)
CONVERSION(run_oct2bin, 8, 2)
CONVERSION(run_oct2dec, 8, 10)
CONVERSION(run_oct2hex, 8, 16)
#undef CONVERSION

/* Microsoft Excel BITAND, BITOR, BITXOR, BITLSHIFT and BITRSHIFT.
 * Check the 48-bit result before shifting to avoid machine-word overflow. */
static Value bit_operation(Call *call) {
  double a = number_at(call, 0), b = number_at(call, 1);
  if (a < 0 || a >= 0x1p48 || a != floor(a) || b != floor(b)) {
    return bad_number();
  }
  uint64_t x = (uint64_t)a;
  char operation = call->function->name[3];
  if (operation == 'L' || operation == 'R') {
    if (fabs(b) > 53) {
      return bad_number();
    }
    int shift = operation == 'L' ? (int)b : -(int)b;
    if (shift < 0) {
      return value_number((double)(x >> -shift));
    }
    if (x > (((UINT64_C(1) << 48) - 1) >> shift)) {
      return bad_number();
    }
    return value_number((double)(x << shift));
  }
  if (b < 0 || b >= 0x1p48) {
    return bad_number();
  }
  uint64_t y = (uint64_t)b;
  return value_number((double)(operation == 'A'   ? x & y
                               : operation == 'O' ? x | y
                                                  : x ^ y));
}

/* Microsoft Excel CONVERT, Measurement systems, for spellings and categories.
 * Factors derived from BIPM SI Brochure 9, NIST SP 811 Appendix B, CODATA
 * 2022 (atomic mass), IAU 2015 Resolution B2 (parsec) and IEC 80000-13.
 * Scales are per base unit within each category. Temperatures use kelvin. */
typedef enum {
  MASS,
  LENGTH,
  TIME,
  PRESSURE,
  FORCE,
  ENERGY,
  POWER,
  FIELD,
  TEMPERATURE,
  VOLUME,
  AREA,
  DATA,
  SPEED
} Dimension;

typedef struct {
  const char *name;
  Dimension dimension;
  double scale;
  bool metric;
  double offset;
} Unit;

#define U(name, dim, scale) {name, dim, scale, false, 0}
#define M(name, dim, scale) {name, dim, scale, true, 0}
#define POUND 0.45359237
#define FOOT 0.3048
#define GALLON 0.003785411784
#define HP (550 * FOOT * POUND * 9.80665)
static const Unit units[] = {M("g", MASS, 0.001),
                             U("sg", MASS, POUND * 9.80665 / FOOT),
                             U("lbm", MASS, POUND),
                             M("u", MASS, 1.66053906892e-27),
                             U("ozm", MASS, POUND / 16),
                             U("grain", MASS, POUND / 7000),
                             U("cwt", MASS, 100 * POUND),
                             U("shweight", MASS, 100 * POUND),
                             U("uk_cwt", MASS, 112 * POUND),
                             U("lcwt", MASS, 112 * POUND),
                             U("hweight", MASS, 112 * POUND),
                             U("stone", MASS, 14 * POUND),
                             U("ton", MASS, 2000 * POUND),
                             U("uk_ton", MASS, 2240 * POUND),
                             U("LTON", MASS, 2240 * POUND),
                             U("brton", MASS, 2240 * POUND),
                             M("m", LENGTH, 1),
                             U("mi", LENGTH, 1609.344),
                             U("Nmi", LENGTH, 1852),
                             U("in", LENGTH, 0.0254),
                             U("ft", LENGTH, FOOT),
                             U("yd", LENGTH, 3 * FOOT),
                             M("ang", LENGTH, 1e-10),
                             U("ell", LENGTH, 45 * 0.0254),
                             M("ly", LENGTH, 9.4607304725808e15),
                             M("parsec", LENGTH, 3.0856775814913673e16),
                             M("pc", LENGTH, 3.0856775814913673e16),
                             U("Picapt", LENGTH, 0.0254 / 72),
                             U("Pica", LENGTH, 0.0254 / 72),
                             U("pica", LENGTH, 0.0254 / 6),
                             U("survey_mi", LENGTH, 5280.0 * 1200 / 3937),
                             U("yr", TIME, 31557600),
                             U("day", TIME, 86400),
                             U("d", TIME, 86400),
                             U("hr", TIME, 3600),
                             U("mn", TIME, 60),
                             U("min", TIME, 60),
                             M("sec", TIME, 1),
                             M("s", TIME, 1),
                             M("Pa", PRESSURE, 1),
                             M("p", PRESSURE, 1),
                             M("atm", PRESSURE, 101325),
                             M("at", PRESSURE, 101325),
                             M("mmHg", PRESSURE, 133.322387415),
                             U("psi", PRESSURE, POUND * 9.80665 / (0.0254 * 0.0254)),
                             M("Torr", PRESSURE, 101325.0 / 760),
                             M("N", FORCE, 1),
                             M("dyn", FORCE, 1e-5),
                             M("dy", FORCE, 1e-5),
                             U("lbf", FORCE, POUND * 9.80665),
                             M("J", ENERGY, 1),
                             M("e", ENERGY, 1e-7),
                             M("c", ENERGY, 4.184),
                             M("cal", ENERGY, 4.1868),
                             M("eV", ENERGY, 1.602176634e-19),
                             M("ev", ENERGY, 1.602176634e-19),
                             U("HPh", ENERGY, HP * 3600),
                             U("hh", ENERGY, HP * 3600),
                             M("Wh", ENERGY, 3600),
                             M("wh", ENERGY, 3600),
                             U("flb", ENERGY, FOOT * POUND * 9.80665),
                             U("BTU", ENERGY, 1055.05585262),
                             U("btu", ENERGY, 1055.05585262),
                             U("HP", POWER, HP),
                             U("h", POWER, HP),
                             U("PS", POWER, 735.49875),
                             M("W", POWER, 1),
                             M("w", POWER, 1),
                             M("T", FIELD, 1),
                             M("ga", FIELD, 1e-4),
                             {"C", TEMPERATURE, 1, false, 273.15},
                             {"cel", TEMPERATURE, 1, false, 273.15},
                             {"F", TEMPERATURE, 5.0 / 9, false, 459.67 * 5 / 9},
                             {"fah", TEMPERATURE, 5.0 / 9, false, 459.67 * 5 / 9},
                             M("K", TEMPERATURE, 1),
                             M("kel", TEMPERATURE, 1),
                             U("Rank", TEMPERATURE, 5.0 / 9),
                             {"Reau", TEMPERATURE, 1.25, false, 273.15},
                             U("tsp", VOLUME, GALLON / 768),
                             U("tspm", VOLUME, 5e-6),
                             U("tbs", VOLUME, GALLON / 256),
                             U("oz", VOLUME, GALLON / 128),
                             U("cup", VOLUME, GALLON / 16),
                             U("pt", VOLUME, GALLON / 8),
                             U("us_pt", VOLUME, GALLON / 8),
                             U("uk_pt", VOLUME, 0.00454609 / 8),
                             U("qt", VOLUME, GALLON / 4),
                             U("uk_qt", VOLUME, 0.00454609 / 4),
                             U("gal", VOLUME, GALLON),
                             U("uk_gal", VOLUME, 0.00454609),
                             M("l", VOLUME, 0.001),
                             M("L", VOLUME, 0.001),
                             M("lt", VOLUME, 0.001),
                             U("barrel", VOLUME, GALLON * 42),
                             U("bushel", VOLUME, 0.03523907016688),
                             U("GRT", VOLUME, 100 * FOOT * FOOT * FOOT),
                             U("regton", VOLUME, 100 * FOOT * FOOT * FOOT),
                             U("MTON", VOLUME, 40 * FOOT * FOOT * FOOT),
                             U("uk_acre", AREA, 43560 * FOOT * FOOT),
                             U("us_acre", AREA, 43560.0 * 1200 / 3937 * 1200 / 3937),
                             M("ar", AREA, 100),
                             U("ha", AREA, 10000),
                             U("Morgen", AREA, 2500),
                             M("bit", DATA, 1),
                             M("byte", DATA, 8),
                             U("admkn", SPEED, 6080 * FOOT / 3600),
                             U("kn", SPEED, 1852.0 / 3600),
                             M("m/h", SPEED, 1.0 / 3600),
                             M("m/hr", SPEED, 1.0 / 3600),
                             M("m/s", SPEED, 1),
                             M("m/sec", SPEED, 1),
                             U("mph", SPEED, 1609.344 / 3600)};
#undef U
#undef M
#undef POUND
#undef FOOT
#undef GALLON
#undef HP

static const Unit *find_unit(const char *text, size_t length) {
  for (size_t i = 0; i < sizeof units / sizeof *units; i++) {
    if (strlen(units[i].name) == length && !memcmp(text, units[i].name, length)) {
      return &units[i];
    }
  }
  return NULL;
}

/* Match complete symbols before splitting a prefix (e.g. min and mmHg).
 * A prefix on a square or cube applies to the length before exponentiation. */
static bool read_unit(Value name, Unit *out) {
  static const struct {
    const char *symbol;
    double factor;
  } prefixes[] = {
      {"da", 10},     {"Y", 1e24},    {"Z", 1e21},    {"E", 1e18},    {"P", 1e15},
      {"T", 1e12},    {"G", 1e9},     {"M", 1e6},     {"k", 1e3},     {"h", 100},
      {"e", 10},      {"d", 0.1},     {"c", 1e-2},    {"m", 1e-3},    {"u", 1e-6},
      {"n", 1e-9},    {"p", 1e-12},   {"f", 1e-15},   {"a", 1e-18},   {"z", 1e-21},
      {"y", 1e-24},   {"Yi", 0x1p80}, {"Zi", 0x1p70}, {"Ei", 0x1p60}, {"Pi", 0x1p50},
      {"Ti", 0x1p40}, {"Gi", 0x1p30}, {"Mi", 0x1p20}, {"ki", 0x1p10}};

  const char *text = name.as.text;
  size_t length = name.length;
  int power = 1;
  if (length && (text[length - 1] == '2' || text[length - 1] == '3')) {
    power = text[--length] - '0';
    if (length && text[length - 1] == '^') {
      length--;
    }
  }
  const Unit *unit = find_unit(text, length);
  double scale = 1;
  for (size_t i = 0; !unit && i < sizeof prefixes / sizeof *prefixes; i++) {
    const char *prefix = prefixes[i].symbol;
    size_t n = strlen(prefix);
    if (length <= n || memcmp(text, prefix, n)) {
      continue;
    }
    unit = find_unit(text + n, length - n);
    if (!unit || !unit->metric || (prefix[1] == 'i' && unit->dimension != DATA)) {
      unit = NULL;
      continue;
    }
    scale = prefixes[i].factor;
  }
  if (!unit) {
    return false;
  }
  *out = *unit;
  out->scale *= scale;
  if (power != 1) {
    if (unit->dimension != LENGTH) {
      return false;
    }
    out->dimension = power == 2 ? AREA : VOLUME;
    out->scale = pow(out->scale, power);
  }
  return true;
}

static Value run_convert(Call *call) {
  Unit from, to;
  if (!read_unit(call->args[1], &from) || !read_unit(call->args[2], &to) ||
      from.dimension != to.dimension) {
    return value_error(FORMULA_ERROR_MISSING);
  }
  return value_number(number_at(call, 0) * (from.scale / to.scale) +
                      (from.offset - to.offset) / to.scale);
}

const FormulaFunction formula_conversions_functions[] = {
    {"BASE", "nn|n", run_base, NULL, false},
    {"BIN2DEC", "s", run_bin2dec, NULL, false},
    {"BIN2HEX", "s|n", run_bin2hex, NULL, false},
    {"BIN2OCT", "s|n", run_bin2oct, NULL, false},
    {"BITAND", "nn", bit_operation, NULL, false},
    {"BITLSHIFT", "nn", bit_operation, NULL, false},
    {"BITOR", "nn", bit_operation, NULL, false},
    {"BITRSHIFT", "nn", bit_operation, NULL, false},
    {"BITXOR", "nn", bit_operation, NULL, false},
    {"CONVERT", "nss", run_convert, NULL, false},
    {"DEC2BIN", "n|n", run_dec2bin, NULL, false},
    {"DEC2HEX", "n|n", run_dec2hex, NULL, false},
    {"DEC2OCT", "n|n", run_dec2oct, NULL, false},
    {"DECIMAL", "sn", run_decimal, NULL, false},
    {"HEX2BIN", "s|n", run_hex2bin, NULL, false},
    {"HEX2DEC", "s", run_hex2dec, NULL, false},
    {"HEX2OCT", "s|n", run_hex2oct, NULL, false},
    {"OCT2BIN", "s|n", run_oct2bin, NULL, false},
    {"OCT2DEC", "s", run_oct2dec, NULL, false},
    {"OCT2HEX", "s|n", run_oct2hex, NULL, false},
    {NULL, NULL, NULL, NULL, false}};
