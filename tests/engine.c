/* Calculates the cases of a file and compares each result. Built with the system
 * compiler, so sanitizers and 32-bit builds see the same code that ZX runs.
 *
 *   sheet Data          starts a sheet, the first one holds the formulas
 *   A1<TAB>12           fills a cell as typed text
 *   A1:B2<TAB>=...      fills an imported array with a shared tree
 *   sparse              enumerate stored cells in ranges
 *   feed                supply the synthetic room and mode tags
 *   typed 5%<TAB>0.05<TAB>0%   reads typed text and compares value and number format
 *   move 1 2 =A1<TAB>=C2   compares a rewritten formula. The other changes are
 *                       wrap ROWS COLUMNS HEIGHT WIDTH, rows START COUNT SHEET,
 *                       columns START COUNT SHEET, rename OLD NEW and keep
 *   =SUM(A1:A3)<TAB>60  calculates and compares, {=...} as an array formula
 *
 * Results are written as formulas: 60, "text", TRUE, #N/A or {1,2;3,4}. With -p
 * the program prints results in place of comparing them. */

#include "../dates.h"
#include "../internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SHEETS = 8, ROWS = 200, COLUMNS = 40, LINE = 70000 };

typedef struct {
  char *text, *result;
  FormulaTree *tree;
  FormulaValue value;
  int state;
  bool array;
  int y, x;
} Cell;

typedef struct {
  char name[64];
  Cell cells[ROWS][COLUMNS];
} Sheet;

static Sheet *sheets[SHEETS];
static int sheet_total;
static FormulaHost host;

static Value latest(void *state, const char *tag, uint32_t length) {
  (void)state;
  if (length == 4 && !memcmp(tag, "room", 4)) return value_number(21.5);
  if (length == 4 && !memcmp(tag, "mode", 4)) return value_text("idle", 4);
  return value_error(FORMULA_ERROR_MISSING);
}
static int descriptions;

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
    cell->value = calculate(cell->tree, &arena, sheet, row - cell->y,
                            column - cell->x, cell->array);
    if (cell->value.kind == FORMULA_MATRIX) {
      cell->value = matrix_spread(cell->value.as.matrix, cell->y, cell->x);
    }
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

static void each_cell(void *state, int32_t sheet, const FormulaArea *area,
                      FormulaVisit visit, void *visitor) {
  for (int row = area->top; row <= area->bottom && row < ROWS; row++) {
    for (int col = area->left; col <= area->right && col < COLUMNS; col++) {
      Cell *cell = &sheets[sheet]->cells[row][col];
      if (cell->text || cell->tree) {
        FormulaValue value = cell_value(state, sheet, row, col);
        if (!visit(visitor, row, col, &value)) {
          return;
        }
      }
    }
  }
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
  /* Fail sparse cases if a range starts probing its million empty rows. */
  if (host.each && ++descriptions > ROWS * COLUMNS) {
    fprintf(stderr, "Sparse calculation exceeded the test grid size\n");
    exit(2);
  }
  if (row >= ROWS || column >= COLUMNS) {
    return false;
  }
  const Cell *cell = &sheets[sheet]->cells[row][column];
  if (cell->tree) {
    info->array = cell->array;
    info->row_shift = info->array_row = cell->y;
    info->column_shift = info->array_column = cell->x;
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
      if (!cell->y && !cell->x) {
        formula_tree_free(cell->tree);
      }
    }
    free(sheet);
  }
}

static void coordinates(const char *place, int *y, int *x) {
  int column = 0, row;
  for (; *place >= 'A' && *place <= 'Z'; place++) {
    column = column * 26 + *place - 'A' + 1;
  }
  row = atoi(place);
  if (row < 1 || row > ROWS || column < 1 || column > COLUMNS) {
    exit(2);
  }
  *y = row - 1;
  *x = column - 1;
}

static void fill_cell(const char *place, const char *text) {
  char format[48];
  FormulaCalendar calendar = {2026, false};
  Sheet *sheet = sheets[sheet_total - 1];
  int top, left;
  coordinates(place, &top, &left);
  const char *end = strchr(place, ':');
  if (end) {
    int bottom, right;
    coordinates(end + 1, &bottom, &right);
    FormulaTree *tree = formula_parse(text, strlen(text));
    if (!tree || left > right || top > bottom) {
      exit(2);
    }
    for (int r = top; r <= bottom; r++) {
      for (int c = left; c <= right; c++) {
        Cell *part = &sheet->cells[r][c];
        part->tree = tree;
        part->array = true;
        part->y = r - top;
        part->x = c - left;
      }
    }
    return;
  }
  Cell *cell = &sheet->cells[top][left];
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
    descriptions = 0;
    line[strcspn(line, "\n")] = 0;
    if (!line[0] || (line[0] == '#' && line[1] == ' ')) {
      continue;
    }
    if (!strcmp(line, "feed")) {
      host.last_value = latest;
      continue;
    }
    if (!strcmp(line, "sparse")) {
      host.each = each_cell;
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
