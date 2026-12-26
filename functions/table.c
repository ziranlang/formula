#include "functions.h"

/* Finds functions by name. */

static const FormulaFunction *const tables[] = {
    formula_math_functions,         formula_logic_functions,
    formula_text_functions,         formula_lookup_functions,
    formula_date_functions,         formula_statistics_functions,
    formula_information_functions,  formula_loans_functions,
    formula_depreciation_functions, formula_cashflow_functions,
    formula_conversions_functions,  formula_distributions_functions,
    formula_matrices_functions,     formula_database_functions,
    formula_complex_functions,      formula_bonds_functions,
    formula_arithmetic_functions,   formula_bessel_functions,
    formula_options_functions,      formula_random_functions,
    formula_special_functions,      formula_traffic_functions,
    formula_algebra_functions,      formula_densities_functions,
    formula_normality_functions,    formula_signals_functions,
    formula_known_functions};

enum { TABLES = sizeof tables / sizeof *tables };

/* An open hash table, more than twice as large as the number of names. Filled at
 * the first question. */
enum { SLOTS = 4096, NAME_LIMIT = 40 };

static const FormulaFunction *slots[SLOTS];
static int function_count;

static unsigned slot_of(const char *name, size_t length) {
  /* FNV-1a, G. Fowler, L. Noll, P. Vo. */
  uint32_t hash = 2166136261u;
  for (size_t i = 0; i < length; i++) {
    hash = (hash ^ (unsigned char)name[i]) * 16777619u;
  }
  return (hash ^ hash >> 15) % SLOTS;
}

static bool same_name(const FormulaFunction *function, const char *name,
                      size_t length) {
  return strncmp(function->name, name, length) == 0 && !function->name[length];
}

static void fill_slots(void) {
  for (int table = 0; table < TABLES; table++) {
    for (const FormulaFunction *function = tables[table]; function->name; function++) {
      size_t length = strlen(function->name);
      unsigned slot = slot_of(function->name, length);
      while (slots[slot] && !same_name(slots[slot], function->name, length)) {
        slot = (slot + 1) % SLOTS;
      }
      /* A name that several tables have counts from the first one. */
      if (!slots[slot]) {
        slots[slot] = function;
        function_count++;
      }
    }
  }
}

const FormulaFunction *formula_function(const char *name, size_t length) {
  char upper[NAME_LIMIT];
  if (!function_count) {
    fill_slots();
  }
  if (length == 0 || length >= NAME_LIMIT) {
    return NULL;
  }
  for (size_t i = 0; i < length; i++) {
    upper[i] = name[i] >= 'a' && name[i] <= 'z' ? (char)(name[i] - 32) : name[i];
  }
  /* Excel adds compatibility prefixes to stored formulas. Keep the source
   * spelling for rewrites and look up only the function name. */
  const char *key = upper;
  if (length >= 6 && memcmp(key, "_XLFN.", 6) == 0) {
    key += 6;
    length -= 6;
  }
  if (length >= 6 && memcmp(key, "_XLWS.", 6) == 0) {
    key += 6;
    length -= 6;
  }
  for (unsigned slot = slot_of(key, length); slots[slot]; slot = (slot + 1) % SLOTS) {
    if (same_name(slots[slot], key, length)) {
      return slots[slot];
    }
  }
  return NULL;
}

int formula_function_count(void) {
  if (!function_count) {
    fill_slots();
  }
  return function_count;
}

const FormulaFunction *formula_function_at(int index) {
  if (!function_count) {
    fill_slots();
  }
  for (int slot = 0; slot < SLOTS; slot++) {
    if (slots[slot] && index-- == 0) {
      return slots[slot];
    }
  }
  return NULL;
}
