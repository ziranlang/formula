/* Calculates the cases of a file and compares each result. Built with the system
 * compiler, so sanitizers and 32-bit builds see the same code that ZX runs.
 *
 *   sheet Data          starts a sheet, the first one holds the formulas
 *   A1<TAB>12           fills a cell as typed text
 *   typed 5%<TAB>0.05<TAB>0%   reads typed text and compares value and number format
 *   move 1 2 =A1<TAB>=C2   compares a rewritten formula. The other changes are
 *                       wrap ROWS COLUMNS HEIGHT WIDTH, rows START COUNT SHEET,
 *                       columns START COUNT SHEET, rename OLD NEW and keep
 *   =SUM(A1:A3)<TAB>60  calculates and compares, {=...} as an array formula
 *
 * Results are written as formulas: 60, "text", TRUE, #N/A or {1,2;3,4}. With -p
 * the program prints results in place of comparing them. */

#include "../dates.h"
#include "../engine.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SHEETS = 8, ROWS = 200, COLUMNS = 40, LINE = 70000 };

typedef struct {
  char *text, *result;
  FormulaTree *tree;
  FormulaValue value;
  int state;
} Cell;

typedef struct {
  char name[64];
  Cell cells[ROWS][COLUMNS];
} Sheet;

static Sheet *sheets[SHEETS];
static int sheet_total;
static FormulaHost host;

static FormulaValue calculate(const FormulaTree *tree, FormulaArena *arena, int sheet,
                              int row, int column, bool array) {
  FormulaContext context;
  memset(&context, 0, sizeof context);
  context.host = &host;
  context.arena = arena;
  context.tree = tree;
  context.sheet = sheet;
  context.row = row;
  context.column = column;
  context.array = array;
  return formula_calculate(&context);
}

static FormulaValue cell_value(void *state, int32_t sheet, int32_t row,
                               int32_t column) {
  FormulaValue empty;
  (void)state;
  memset(&empty, 0, sizeof empty);
  if (sheet < 0 || sheet >= sheet_total || row >= ROWS || column >= COLUMNS) {
    return empty;
  }
  Cell *cell = &sheets[sheet]->cells[row][column];
  if (cell->tree && cell->state != 2) {
    FormulaArena arena = {NULL, 0, false};
    if (cell->state == 1) {
      empty.kind = FORMULA_ERROR;
      empty.error = FORMULA_ERROR_CIRCULAR;
      return empty;
    }
    cell->state = 1;
    cell->value = calculate(cell->tree, &arena, sheet, row, column, false);
    if (cell->value.kind == FORMULA_TEXT) {
      cell->result = malloc(cell->value.length + 1);
      memcpy(cell->result, cell->value.as.text, cell->value.length);
      cell->value.as.text = cell->result;
    }
    cell->state = 2;
    formula_arena_free(&arena);
  }
  return cell->value;
}

static void extent(void *state, int32_t *rows, int32_t *columns) {
  (void)state;
  *rows = ROWS;
  *columns = COLUMNS;
}

static int32_t find_sheet(void *state, const char *name, uint32_t length) {
  (void)state;
  for (int i = 0; i < sheet_total; i++) {
    if (formula_compare_text(sheets[i]->name, strlen(sheets[i]->name), name, length) ==
        0) {
      return i;
    }
  }
  return -1;
}

static const char *sheet_name(void *state, int32_t sheet) {
  (void)state;
  return sheets[sheet]->name;
}

static int32_t sheet_count(void *state) {
  (void)state;
  return sheet_total;
}

static bool describe(void *state, int32_t sheet, int32_t row, int32_t column,
                     FormulaCellInfo *info) {
  (void)state;
  if (row >= ROWS || column >= COLUMNS) {
    return false;
  }
  const Cell *cell = &sheets[sheet]->cells[row][column];
  if (cell->tree) {
    info->tree = cell->tree;
    info->formula = cell->tree->text;
    info->formula_length = cell->tree->length;
    info->subtotal = strstr(cell->tree->text, "SUBTOTAL(") != NULL;
  }
  return true;
}

/* 23 December 2026, half past ten in the morning. */
static double now(void *state) {
  (void)state;
  return 46379.4375;
}

static double random_number(void *state) {
  static double value = 0.25;
  (void)state;
  value = value * 5 + 0.125;
  return value -= floor(value);
}

static void add_sheet(const char *name) {
  if (sheet_total == SHEETS) {
    exit(2);
  }
  sheets[sheet_total] = calloc(1, sizeof(Sheet));
  snprintf(sheets[sheet_total]->name, sizeof sheets[0]->name, "%s", name);
  sheet_total++;
}

static void clear_sheets(void) {
  while (sheet_total) {
    Sheet *sheet = sheets[--sheet_total];
    for (int i = 0; i < ROWS * COLUMNS; i++) {
      Cell *cell = &sheet->cells[i / COLUMNS][i % COLUMNS];
      free(cell->text);
      free(cell->result);
      formula_tree_free(cell->tree);
    }
    free(sheet);
  }
}

static void fill_cell(const char *place, const char *text) {
  int column = 0, row;
  char format[48];
  FormulaCalendar calendar = {2026, false};
  for (; *place >= 'A' && *place <= 'Z'; place++) {
    column = column * 26 + *place - 'A' + 1;
  }
  row = atoi(place);
  if (row < 1 || row > ROWS || column < 1 || column > COLUMNS) {
    exit(2);
  }
  Cell *cell = &sheets[sheet_total - 1]->cells[row - 1][column - 1];
  cell->text = malloc(strlen(text) + 1);
  strcpy(cell->text, text);
  cell->tree = formula_parse(text, strlen(text));
  if (!cell->tree) {
    cell->value = formula_read_typed(cell->text, strlen(cell->text), calendar, format);
  }
}

static void print_value(const FormulaValue *value) {
  char digits[FORMULA_NUMBER_TEXT];
  if (value->kind == FORMULA_MATRIX) {
    const FormulaMatrix *matrix = value->as.matrix;
    putchar('{');
    for (int i = 0; i < matrix->rows * matrix->columns; i++) {
      if (i) {
        putchar(i % matrix->columns ? ',' : ';');
      }
      print_value(&matrix->values[i]);
    }
    putchar('}');
  } else if (value->kind == FORMULA_NUMBER) {
    formula_number_text(value->as.number, digits);
    fputs(digits, stdout);
  } else if (value->kind == FORMULA_TEXT) {
    printf("\"%.*s\"", (int)value->length, value->as.text);
  } else if (value->kind == FORMULA_LOGICAL) {
    fputs(value->as.logical ? "TRUE" : "FALSE", stdout);
  } else if (value->kind == FORMULA_ERROR) {
    fputs(formula_error_text(value->error), stdout);
  } else {
    fputs("empty", stdout);
  }
}

static bool same(const FormulaValue *got, const FormulaValue *wanted) {
  if (got->kind == FORMULA_EMPTY && wanted->kind == FORMULA_NUMBER) {
    return wanted->as.number == 0;
  }
  if (got->kind != wanted->kind) {
    return false;
  }
  if (got->kind == FORMULA_MATRIX) {
    const FormulaMatrix *a = got->as.matrix, *b = wanted->as.matrix;
    if (a->rows != b->rows || a->columns != b->columns) {
      return false;
    }
    for (int i = 0; i < a->rows * a->columns; i++) {
      if (!same(&a->values[i], &b->values[i])) {
        return false;
      }
    }
    return true;
  }
  if (got->kind == FORMULA_NUMBER) {
    double a = got->as.number, b = wanted->as.number;
    double room = fabs(b) * 2e-14;
    return a == b || fabs(a - b) <= room;
  }
  if (got->kind == FORMULA_TEXT) {
    return got->length == wanted->length &&
           memcmp(got->as.text, wanted->as.text, got->length) == 0;
  }
  return got->kind == FORMULA_ERROR ? got->error == wanted->error
                                    : got->as.logical == wanted->as.logical;
}

/* Whether typed text gives the value and the number format of a case. */
static bool typed_matches(const char *text, const char *wanted, const char *format) {
  FormulaCalendar calendar = {2026, false};
  FormulaArena arena = {NULL, 0, false};
  char found[48], expected[256];
  FormulaValue value = formula_read_typed(text, strlen(text), calendar, found);
  snprintf(expected, sizeof expected, "=%s", wanted);
  FormulaTree *tree = formula_parse(expected, strlen(expected));
  FormulaValue right = calculate(tree, &arena, 0, 99, 0, false);
  bool good = same(&value, &right) && strcmp(found, format) == 0;
  if (!good) {
    printf("%s gives ", text);
    print_value(&value);
    printf(" with %s, not %s with %s\n", found, wanted, format);
  }
  formula_tree_free(tree);
  formula_arena_free(&arena);
  return good;
}

/* Whether a change of a formula gives the text of a case. */
static bool rewrite_matches(const char *line, const char *wanted) {
  FormulaArena arena = {NULL, 0, false};
  FormulaText out;
  const char *text = strstr(line, " =") + 1;
  char first[64] = "", second[64] = "";
  int a = 0, b = 0, c = 0, d = 0;
  bool kept = strncmp(line, "keep ", 5) == 0;
  FormulaTree *tree =
      kept ? formula_keep(text, strlen(text)) : formula_parse(text, strlen(text));
  memset(&out, 0, sizeof out);
  out.arena = &arena;
  if (!tree) {
    printf("%s is not a formula\n", text);
    return false;
  }
  if (kept || sscanf(line, "move %d %d", &a, &b) == 2) {
    formula_relocate(tree, a, b, &out);
  } else if (sscanf(line, "wrap %d %d %d %d", &a, &b, &c, &d) == 4) {
    formula_wrap(tree, a, b, c, d, &out);
  } else if (sscanf(line, "rename %63s %63s", first, second) == 2) {
    bool gone = strcmp(second, "-") == 0;
    formula_rename_sheet(tree, first, strlen(first), gone ? NULL : second,
                         gone ? 0 : strlen(second), &out);
  } else if (sscanf(line, "%63s %d %d %63s", second, &a, &b, first) == 4) {
    FormulaEdit edit = {first, strlen(first), strcmp(second, "rows") == 0, a, b};
    formula_shift(tree, &edit, strcmp(first, "here") == 0, &out);
  }
  if (kept) {
    FormulaValue value = calculate(tree, &arena, 0, 99, 0, false);
    out.failed = value.error != FORMULA_ERROR_UNSUPPORTED;
  }
  bool good = !out.failed && out.length == strlen(wanted) &&
              memcmp(out.text, wanted, out.length) == 0;
  if (!good) {
    printf("%s gives %.*s, not %s\n", line, (int)out.length, out.text, wanted);
  }
  formula_tree_free(tree);
  formula_arena_free(&arena);
  return good;
}

int main(int count, char **args) {
  if (count == 2 && !strcmp(args[1], "--functions")) {
    int total = formula_function_count();
    for (int i = 0; i < total; i++) {
      const FormulaFunction *fn = formula_function_at(i);
      if (!fn || formula_function(fn->name, strlen(fn->name)) != fn) {
        return 1;
      }
      printf("%s\t%s\n", fn->name, fn->run ? "implemented" : "unsupported");
    }
    return 0;
  }
  static char line[LINE];
  bool print = count > 2 && strcmp(args[1], "-p") == 0, body = false;
  FILE *file = fopen(args[count - 1], "r");
  int number = 0, checked = 0, failed = 0;
  if (count < 2 || !file) {
    return 2;
  }
  host.cell = cell_value;
  host.extent = extent;
  host.find_sheet = find_sheet;
  host.sheet_name = sheet_name;
  host.sheet_count = sheet_count;
  host.describe = describe;
  host.now = now;
  host.random = random_number;
  add_sheet("Sheet1");
  while (fgets(line, sizeof line, file)) {
    number++;
    line[strcspn(line, "\n")] = 0;
    if (!line[0] || (line[0] == '#' && line[1] == ' ')) {
      continue;
    }
    if (strncmp(line, "sheet ", 6) == 0) {
      if (body) {
        clear_sheets();
        add_sheet("Sheet1");
        body = false;
      }
      add_sheet(line + 6);
      continue;
    }
    char *tab = strrchr(line, '\t');
    if (strncmp(line, "typed ", 6) == 0) {
      char *middle = strchr(line, '\t');
      if (!middle || middle == tab) {
        return 2;
      }
      *middle = *tab = 0;
      checked++;
      failed += !typed_matches(line + 6, middle + 1, tab + 1);
      continue;
    }
    if (tab && strstr(line, " =") && line[0] >= 'a' && line[0] <= 'z') {
      *tab = 0;
      checked++;
      failed += !rewrite_matches(line, tab + 1);
      continue;
    }
    if (line[0] != '=' && line[0] != '{') {
      if (!tab) {
        return 2;
      }
      *tab = 0;
      fill_cell(line, tab + 1);
      continue;
    }
    body = true;
    char *wanted = NULL;
    if (tab) {
      *tab = 0;
      wanted = tab + 1;
    }
    bool array = line[0] == '{';
    char *formula = line + array;
    formula[strlen(formula) - array] = 0;
    FormulaArena arena = {NULL, 0, false};
    FormulaTree *tree = formula_parse(formula, strlen(formula));
    FormulaValue value;
    if (tree) {
      value = calculate(tree, &arena, 0, 99, 0, array);
    } else {
      memset(&value, 0, sizeof value);
      value.kind = FORMULA_TEXT;
      value.as.text = "not a formula";
      value.length = 13;
    }
    if (print || !wanted) {
      fflush(stdout);
      printf("%s\t", line);
      print_value(&value);
      putchar('\n');
    } else {
      char *expected = malloc(strlen(wanted) + 2);
      expected[0] = '=';
      strcpy(expected + 1, wanted);
      FormulaTree *other = formula_parse(expected, strlen(expected));
      FormulaValue right;
      memset(&right, 0, sizeof right);
      if (other) {
        right = calculate(other, &arena, 0, 99, 0, wanted[0] == '{');
      }
      checked++;
      if (!other || !same(&value, &right)) {
        failed++;
        printf("%s:%d: %s gives ", args[count - 1], number, line);
        print_value(&value);
        printf(", not %s\n", wanted);
      }
      formula_tree_free(other);
      free(expected);
    }
    formula_tree_free(tree);
    formula_arena_free(&arena);
  }
  fclose(file);
  clear_sheets();
  if (!print) {
    printf("%s: %d of %d\n", args[count - 1], checked - failed, checked);
  }
  return failed != 0;
}
