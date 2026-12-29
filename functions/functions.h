#ifndef ZIRAN_FORMULA_FUNCTIONS_H
#define ZIRAN_FORMULA_FUNCTIONS_H

/* What the function files share. Each file ends with a table of its functions
 * that a line without a name closes. */

#include "../internal.h"

extern const FormulaFunction formula_depreciation_functions[];
extern const FormulaFunction formula_cashflow_functions[];
extern const FormulaFunction formula_conversions_functions[];
extern const FormulaFunction formula_distributions_functions[];
extern const FormulaFunction formula_matrices_functions[];
extern const FormulaFunction formula_database_functions[];
extern const FormulaFunction formula_complex_functions[];
extern const FormulaFunction formula_bonds_functions[];
extern const FormulaFunction formula_arithmetic_functions[];
extern const FormulaFunction formula_bessel_functions[];
extern const FormulaFunction formula_options_functions[];
extern const FormulaFunction formula_random_functions[];
extern const FormulaFunction formula_special_functions[];
extern const FormulaFunction formula_traffic_functions[];
extern const FormulaFunction formula_algebra_functions[];
extern const FormulaFunction formula_densities_functions[];
extern const FormulaFunction formula_normality_functions[];
extern const FormulaFunction formula_signals_functions[];
extern const FormulaFunction formula_loans_functions[];
extern const FormulaFunction formula_math_functions[];
extern const FormulaFunction formula_logic_functions[];
extern const FormulaFunction formula_text_functions[];
extern const FormulaFunction formula_lookup_functions[];
extern const FormulaFunction formula_date_functions[];
extern const FormulaFunction formula_statistics_functions[];
extern const FormulaFunction formula_information_functions[];
/* Names that spreadsheets use and that are not here yet. */
extern const FormulaFunction formula_known_functions[];

#define DATE_FORMAT "yyyy-mm-dd"
#define MOMENT_FORMAT "yyyy-mm-dd hh:mm"

/* ------------------------------------------------------------------- arguments */

/* Whether an optional argument is there and not left out between commas. */
static inline bool given(const Call *call, int index) {
  return index < call->count && call->args[index].kind != FORMULA_MISSING;
}

static inline double number_at(const Call *call, int index) {
  return call->args[index].as.number;
}

static inline double number_or(const Call *call, int index, double other) {
  return given(call, index) ? call->args[index].as.number : other;
}

/* A choice between a few whole numbers. Every other number gives one that is not among
 * them. */
static inline int choice_or(const Call *call, int index, int other) {
  double value = number_or(call, index, other);
  return value > -1000 && value < 1000 ? (int)value : value < 0 ? -1000 : 1000;
}

static inline bool logical_or(const Call *call, int index, bool other) {
  return given(call, index) ? call->args[index].as.logical : other;
}

static inline Value bad_number(void) {
  return value_error(FORMULA_ERROR_NUMBER);
}

static inline Value bad_value(void) {
  return value_error(FORMULA_ERROR_VALUE);
}

static inline double truncate(double value) {
  return value < 0 ? ceil(value) : floor(value);
}

/* ------------------------------------------------------------------- sequences */

/* Gets every value of the arguments. DIRECT is false for values in cells and
 * arrays. Empty cells are left out. Returns false to stop. */
typedef bool (*Visit)(void *state, const Value *value, bool direct);
void each_value(Call *call, int first, int end, Visit visit, void *state);

/* Numbers in the arena, or the error that ended collecting them. */
typedef struct FormulaNumbers {
  double *items;
  int32_t count, room;
  int error;
  FormulaArena *arena;
  /* Text counts as zero and TRUE as one, as in the functions ending in A. */
  bool all;
} Numbers;

/* The numbers among the arguments from FIRST up to END. Text and logicals do not
 * count and an error ends the call, OpenFormula 6.3.7. */
Numbers numbers_from(Call *call, int first, int end, bool all);
bool add_number(Numbers *numbers, double value);
/* The numbers of two arguments of equal size, at places where both hold one. */
int number_pairs(Call *call, int left, int right, int mismatch, Numbers *first,
                 Numbers *second);

/* Exact until the last step, so the order of the numbers makes no difference. */
double sum_of(const double *items, int32_t count);
double mean_of(const double *items, int32_t count);
double squares_around(const double *items, int32_t count, double mean);
void sort_numbers(double *items, int32_t count);

/* A range or array read one value at a time, so large ranges need no copy. */
typedef struct {
  Context *context;
  /* NULL for a range. */
  const Matrix *matrix;
  Area area;
  int32_t rows, columns;
} View;

/* Returns an error for several areas or sheets. Whole columns end with the
 * content. */
int view_of(Context *context, Value value, View *view);
Value view_at(const View *view, int32_t row, int32_t column);

/* The value at a place counted along the rows. */
static inline Value view_item(const View *view, int32_t index) {
  return view_at(view, index / view->columns, index % view->columns);
}

/* Part of a view, still a reference when it was one. */
Value view_slice(const View *view, int32_t row, int32_t column, int32_t rows,
                 int32_t columns);

/* ------------------------------------------------------------------ conditions */

/* What COUNTIF and its relatives look for, OpenFormula 4.11.8. */
typedef struct FormulaCondition {
  /* '=', 'n', '<', 'l', '>' or 'g'. */
  int mark;
  Value value;
  /* "" and "=" ask for empty cells. */
  bool empty, pattern;
} Condition;

Condition read_condition(Context *context, Value value);
bool meets(const Condition *condition, const Value *value);

/* Finds wildcards: * for any text, ? for one character and ~ before one that
 * stands for itself. WHOLE wants all of the text. Returns the byte where the
 * match starts or -1. */
int64_t find_pattern(const char *text, size_t length, const char *pattern,
                     size_t pattern_length, size_t from, bool whole);
bool has_wildcards(const Value *value);

/* ------------------------------------------------------------------------ text */

/* The next character of UTF-8 text. Broken bytes count as themselves. */
unsigned next_code(const char *text, size_t length, size_t *at);
unsigned fold_code(unsigned code);
int32_t count_codes(const char *text, size_t length);
void append_code(FormulaText *out, unsigned code);
void append_value(FormulaText *out, Value text);
Value finish_text(const FormulaText *out);

/* ---------------------------------------------------------------------- numbers */

double round_half_up(double value, double places);
double round_up(double value, double places);
double round_down(double value, double places);
/* How often UNIT goes into a value, without the noise after fifteen digits. */
double units_in(double value, double unit);
double sin_pi(double x);
double cos_pi(double x);
double gamma_function(double x);
/* The logarithm of the absolute value of the gamma function. */
double log_gamma(double x);
double binomial(double n, double k);

#endif
