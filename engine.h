#ifndef ZIRAN_FORMULA_ENGINE_H
#define ZIRAN_FORMULA_ENGINE_H

/* Spreadsheet formulas in C99: reading, calculating and rewriting them. The
 * caller owns the cells and answers for them through FormulaHost, so a program
 * can calculate over any storage. Syntax and functions follow OpenFormula (ODF
 * 1.3 part 4). Text is UTF-8 with an explicit length. Nothing here depends on
 * the ZX runtime. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FORMULA_ROWS 16777216
#define FORMULA_COLUMNS 16384
/* Longest formula and deepest nesting that the reader accepts. */
#define FORMULA_TEXT_LIMIT 65536
/* The longest text a formula can give, in bytes. */
#define FORMULA_RESULT_LIMIT 1048576
/* Bytes that one calculation may hold at a time. */
#define FORMULA_MEMORY 536870912
#define FORMULA_DEPTH_LIMIT 200
/* Most values one calculated array may hold. */
#define FORMULA_MATRIX_LIMIT 16777216

typedef enum {
  FORMULA_EMPTY,
  FORMULA_NUMBER,
  FORMULA_TEXT,
  FORMULA_LOGICAL,
  FORMULA_ERROR,
  FORMULA_MATRIX,
  FORMULA_REFERENCE,
  /* An argument left out between separators. Only functions see it. */
  FORMULA_MISSING
} FormulaKind;

/* The first seven follow ERROR.TYPE, OpenFormula 6.13.11. */
typedef enum {
  FORMULA_ERROR_NONE,
  FORMULA_ERROR_NULL,
  FORMULA_ERROR_DIVIDE,
  FORMULA_ERROR_VALUE,
  FORMULA_ERROR_REFERENCE,
  FORMULA_ERROR_NAME,
  FORMULA_ERROR_NUMBER,
  FORMULA_ERROR_MISSING,
  /* A known function without an implementation. The formula stays as written. */
  FORMULA_ERROR_UNSUPPORTED,
  /* A formula that depends on its own result without settling on one. */
  FORMULA_ERROR_CIRCULAR,
  FORMULA_ERROR_MEMORY,
  FORMULA_ERROR_CALC,
  FORMULA_ERROR_COUNT
} FormulaError;

typedef struct FormulaMatrix FormulaMatrix;
typedef struct FormulaAreas FormulaAreas;

typedef struct {
  uint8_t kind;
  uint8_t error;
  /* Bytes of a text. */
  uint32_t length;

  union {
    double number;
    bool logical;
    const char *text;
    const FormulaMatrix *matrix;
    const FormulaAreas *areas;
  } as;
} FormulaValue;

struct FormulaMatrix {
  int32_t rows, columns;
  FormulaValue *values;
};

/* Zero-based and inclusive. last_sheet differs from sheet in Jan:Mar!A1. */
typedef struct {
  int32_t sheet, last_sheet;
  int32_t top, left, bottom, right;
} FormulaArea;

struct FormulaAreas {
  int32_t count;
  FormulaArea *areas;
};

/* ------------------------------------------------------------------- memory */

/* Values of one calculation live here and go away together. */
typedef struct FormulaBlock FormulaBlock;

typedef struct {
  FormulaBlock *top;
  size_t total;
  /* Set once the running calculation met #UNSUPPORTED!. */
  bool unsupported;
} FormulaArena;

typedef struct {
  FormulaBlock *block;
  size_t used;
} FormulaMark;

/* Eight-byte aligned, or NULL when memory is exhausted. */
void *formula_allocate(FormulaArena *arena, size_t size);
FormulaMark formula_mark(const FormulaArena *arena);
void formula_release(FormulaArena *arena, FormulaMark mark);
void formula_arena_free(FormulaArena *arena);

/* ----------------------------------------------------------------- formulas */

enum {
  FORMULA_FIXED_ROW = 1,
  FORMULA_FIXED_COLUMN = 2,
  FORMULA_FIXED_LAST_ROW = 4,
  FORMULA_FIXED_LAST_COLUMN = 8,
  /* Written as one cell, a range of whole rows or one of whole columns. */
  FORMULA_ONE_CELL = 16,
  FORMULA_WHOLE_ROWS = 32,
  FORMULA_WHOLE_COLUMNS = 64
};

/* A reference as written. Sheet names point into the formula's strings. */
typedef struct {
  int32_t row, column, last_row, last_column;
  uint32_t flags;
  uint32_t sheet, sheet_length;
  uint32_t last_sheet, last_sheet_length;
} FormulaReference;

typedef enum {
  FORMULA_TOKEN_REFERENCE,
  FORMULA_TOKEN_NUMBER,
  FORMULA_TOKEN_TEXT,
  FORMULA_TOKEN_WORD,
  FORMULA_TOKEN_ERROR,
  FORMULA_TOKEN_NAME,
  FORMULA_TOKEN_FUNCTION,
  FORMULA_TOKEN_OPERATOR,
  FORMULA_TOKEN_ARGUMENT,
  FORMULA_TOKEN_COLUMN,
  FORMULA_TOKEN_ROW,
  FORMULA_TOKEN_OPEN,
  FORMULA_TOKEN_CLOSE,
  FORMULA_TOKEN_BRACE_OPEN,
  FORMULA_TOKEN_BRACE_CLOSE
} FormulaTokenKind;

/* What each part of the text is, for writing it another way. */
typedef struct {
  uint8_t kind;
  /* The operator's character. "<=" is 'l', ">=" 'g' and "<>" 'n'. */
  uint8_t mark;
  uint32_t start, end;
  /* Which reference, for FORMULA_TOKEN_REFERENCE and names with a sheet. */
  int32_t reference;
} FormulaToken;

typedef struct FormulaNode FormulaNode;

typedef struct {
  /* The text with its leading "=" and a final NUL. */
  const char *text;
  uint32_t length;
  int32_t token_count, reference_count, node_count, root;
  const FormulaToken *tokens;
  const FormulaReference *references;
  const FormulaNode *nodes;
  /* Unquoted texts and names. */
  const char *strings;
  /* Uses a function such as RAND, or one whose cells are only known later. */
  bool changing;
  /* Calls a function that is not there, or was kept without reading it. */
  bool incomplete;
} FormulaTree;

/* Reads a formula that starts with "=". NULL when it is not one. The caller
 * frees the result with formula_tree_free. */
FormulaTree *formula_parse(const char *text, size_t length);
void formula_tree_free(FormulaTree *tree);
/* Holds a formula of a file that formula_parse cannot read, such as one with columns of
 * a table. Its value is #UNSUPPORTED! and its text stays as it is. */
FormulaTree *formula_keep(const char *text, size_t length);
bool formula_kept(const FormulaTree *tree);
/* Whether the formula calls the function NAME, in capitals. */
bool formula_calls(const FormulaTree *tree, const char *name);
/* Whether every name in the formula is a function or one that FIND knows. */
bool formula_names_known(const FormulaTree *tree,
                         bool (*find)(void *state, const char *name, size_t length),
                         void *state);

/* -------------------------------------------------------------- calculation */

/* What CELL and FORMULA ask about a cell. Texts live until the next call. */
typedef struct {
  const char *formula, *format;
  uint32_t formula_length, format_length;
  int align;
  bool unlocked;
  bool hidden_row;
  bool subtotal;
  /* Zero for the default width, otherwise points. */
  double width;
  /* Borrowed for the calculation of a what-if table. */
  const FormulaTree *tree;
  int32_t row_shift, column_shift;
  /* Array members share the anchor tree. Shifts above refer to the member,
   * these zero-based offsets give its position relative to the anchor. */
  bool array;
  int32_t array_row, array_column;
} FormulaCellInfo;

typedef bool (*FormulaVisit)(void *state, int32_t row, int32_t column,
                             const FormulaValue *value);

/* Optional host feed for ATL_LAST. Return the latest scalar for a tag or
 * FORMULA_ERROR_MISSING. Text must remain valid throughout evaluation. */
typedef FormulaValue (*FormulaLastValue)(void *state, const char *tag, uint32_t length);

/* The program that holds the cells. Every function gets STATE first. Only cell
 * is required. */
typedef struct {
  void *state;
  /* The calculated value of a cell. Its text lives until the cell changes. */
  FormulaValue (*cell)(void *state, int32_t sheet, int32_t row, int32_t column);
  /* Calls VISIT for each stored cell of one sheet by row until it returns
   * false. Without it every cell of the area is asked for. */
  void (*each)(void *state, int32_t sheet, const FormulaArea *area, FormulaVisit visit,
               void *visitor);
  /* Rows and columns in use, at least one. Whole columns end there. */
  void (*extent)(void *state, int32_t *rows, int32_t *columns);
  /* The sheet with a name, compared without case, or -1. */
  int32_t (*find_sheet)(void *state, const char *name, uint32_t length);
  const char *(*sheet_name)(void *state, int32_t sheet);
  int32_t (*sheet_count)(void *state);
  /* A named expression, where it counts from and the sheet it belongs to. */
  const FormulaTree *(*find_name)(void *state, int32_t sheet, const char *name,
                                  uint32_t length, int32_t *row, int32_t *column,
                                  int32_t *home);
  bool (*describe)(void *state, int32_t sheet, int32_t row, int32_t column,
                   FormulaCellInfo *info);
  /* Local time as a serial day, minutes ahead of UTC and numbers in [0, 1). Without a
   * clock or random numbers their functions give errors. Without a zone local time is
   * UTC. */
  double (*now)(void *state);
  double (*zone)(void *state, double serial);
  double (*random)(void *state);
  /* Locate a displayed pivot result using the table definition. PAIRS holds
   * consecutive field/item values. The evaluator reads the returned cell. */
  bool (*pivot)(void *state, const FormulaArea *table, const FormulaValue *measure,
                const FormulaValue *pairs, int count, int32_t *row, int32_t *column);
  FormulaLastValue last_value;
} FormulaHost;

typedef struct FormulaContext {
  const FormulaHost *host;
  FormulaArena *arena;
  const FormulaTree *tree;
  /* The cell being calculated. */
  int32_t sheet, row, column;
  /* How far relative references moved from where the formula was written. */
  int32_t row_shift, column_shift;
  /* Ranges give all their values, as in an array formula. */
  bool array;
  bool from_1904;
  int depth;
  const struct FormulaBinding *bindings;
  struct FormulaTrial *trial;
} FormulaContext;

/* The result as one value, or a matrix in array mode. What depends on a function
 * that is not there yet is #UNSUPPORTED! as well, even inside IFERROR or COUNT.
 * Otherwise a wrong number would look like a right one. */
FormulaValue formula_calculate(FormulaContext *context);

/* Calls VISIT for each area the formula reads, following names. */
typedef void (*FormulaAreaVisit)(void *state, const FormulaArea *area);
void formula_precedents(FormulaContext *context, FormulaAreaVisit visit, void *state);

/* Whether a formula is nothing but areas, so that formula_precedents tells all of it.
 */
bool formula_only_areas(FormulaContext *context);

/* The number format of a result, such as a date from TODAY(), or "". */
const char *formula_result_format(const FormulaTree *tree);

/* ---------------------------------------------------------------- functions */

typedef struct FormulaCall FormulaCall;
typedef FormulaValue (*FormulaRun)(FormulaCall *call);

/* One letter per argument:
 *   n number   s text   b logical   v any value   e any value or error
 *   r reference, matrix or value    m the same, as an array expression
 *   a like r and errors too
 *   l calculated when the function asks
 * "|" starts the optional ones and "*" the group that repeats. */
typedef struct {
  const char *name;
  const char *signature;
  FormulaRun run;
  /* The number format of the result, or NULL. */
  const char *format;
  bool changing;
} FormulaFunction;

/* Finds a function without regard to case, or NULL. */
const FormulaFunction *formula_function(const char *name, size_t length);
int formula_function_count(void);
const FormulaFunction *formula_function_at(int index);

/* ------------------------------------------------------------------- values */

const char *formula_error_text(FormulaError error);
FormulaError formula_error_from(const char *text, size_t length);
/* Numbers before text before logicals, text without regard to case. */
int formula_compare(const FormulaValue *left, const FormulaValue *right);
int formula_compare_text(const char *left, size_t left_length, const char *right,
                         size_t right_length);

/* The shortest text that reads back as the same number, such as 1E+20. */
#define FORMULA_NUMBER_TEXT 32
int formula_number_text(double value, char text[FORMULA_NUMBER_TEXT]);

/* A typed number with the format it implies: 5% is 0.05 as 0%. */
typedef struct {
  double value;
  char format[48];
} FormulaTyped;

/* What a typed number needs to know about the day it is typed. */
typedef struct {
  int year;
  bool from_1904;
} FormulaCalendar;

bool formula_read_number(const char *text, size_t length, FormulaCalendar calendar,
                         FormulaTyped *typed);
/* What a cell stores for typed text that is no formula. A text result points
 * into TEXT. FORMAT may be empty. */
FormulaValue formula_read_typed(const char *text, size_t length,
                                FormulaCalendar calendar, char format[48]);

/* ----------------------------------------------------------------- formats */

/* Shows a value with a number format code, ECMA-376 part 1, 18.8.31. The text
 * lives in the arena. COLOR may be NULL and gets 0xRRGGBBAA or zero. An error
 * comes back when the format cannot show the number, such as a date after the
 * year 9999. */
FormulaValue formula_format(FormulaArena *arena, const FormulaValue *value,
                            const char *format, size_t format_length, bool from_1904,
                            uint32_t *color);

typedef enum {
  FORMULA_FORMAT_GENERAL,
  FORMULA_FORMAT_NUMBER,
  FORMULA_FORMAT_PERCENT,
  FORMULA_FORMAT_DATE,
  FORMULA_FORMAT_TEXT
} FormulaFormatKind;

FormulaFormatKind formula_format_kind(const char *format, size_t length);
/* Adds or removes one decimal place. Zero when the code has no place for it or
 * OUT is too small, otherwise the new length. */
size_t formula_format_decimals(const char *format, size_t length, bool more, char *out,
                               size_t capacity);

/* ---------------------------------------------------------------- rewriting */

/* Text that grows inside an arena. Start with only the arena set. */
typedef struct {
  FormulaArena *arena;
  char *text;
  size_t length, capacity;
  /* Memory ran out, the text is not complete. */
  bool failed;
} FormulaText;

void formula_append(FormulaText *out, const char *text, size_t length);

/* The text for a cell ROWS and COLUMNS away. References that leave the sheet
 * become #REF!. */
void formula_relocate(const FormulaTree *tree, int32_t rows, int32_t columns,
                      FormulaText *out);
/* The same on a sheet of HEIGHT by WIDTH cells where what leaves one side comes back at
 * the other. Conditional formats store their references so, counted from A1. */
void formula_wrap(const FormulaTree *tree, int32_t rows, int32_t columns,
                  int32_t height, int32_t width, FormulaText *out);

/* Rows or columns inserted before START, or deleted from it when COUNT is
 * negative, on the sheet called NAME. */
typedef struct {
  const char *name;
  size_t name_length;
  bool rows;
  int32_t start, count;
} FormulaEdit;

/* The text after an edit. LOCAL says the formula stands on the edited sheet.
 * False when nothing changed. */
bool formula_shift(const FormulaTree *tree, const FormulaEdit *edit, bool local,
                   FormulaText *out);
/* Follows a sheet to its new name. A NULL name was deleted. */
bool formula_rename_sheet(const FormulaTree *tree, const char *name, size_t length,
                          const char *next, size_t next_length, FormulaText *out);
void formula_append_sheet(FormulaText *out, const char *name, size_t length);
void formula_append_column(FormulaText *out, int32_t column);

#endif
