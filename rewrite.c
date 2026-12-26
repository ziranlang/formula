#include "internal.h"

/* Writes a formula's text again with other references: for a copy in another
 * cell, after rows or columns moved and after a sheet got another name. All other
 * text stays as it was typed. */

void formula_append(FormulaText *out, const char *text, size_t length) {
  if (out->failed) {
    return;
  }
  if (out->length + length + 1 > out->capacity) {
    size_t capacity = out->capacity ? out->capacity * 2 : 64;
    while (capacity < out->length + length + 1) {
      capacity *= 2;
    }
    char *larger = formula_allocate(out->arena, capacity);
    if (!larger) {
      out->failed = true;
      return;
    }
    if (out->length) {
      memcpy(larger, out->text, out->length);
    }
    out->text = larger;
    out->capacity = capacity;
  }
  if (length) {
    memcpy(out->text + out->length, text, length);
  }
  out->length += length;
  out->text[out->length] = 0;
}

void formula_append_column(FormulaText *out, int32_t column) {
  char letters[4];
  int at = 4;
  for (int32_t rest = column + 1; rest > 0; rest = (rest - 1) / 26) {
    letters[--at] = (char)('A' + (rest - 1) % 26);
  }
  formula_append(out, letters + at, (size_t)(4 - at));
}

static void append_row(FormulaText *out, int32_t row) {
  char digits[12];
  int at = 12;
  for (int32_t rest = row + 1; rest > 0; rest /= 10) {
    digits[--at] = (char)('0' + rest % 10);
  }
  formula_append(out, digits + at, (size_t)(12 - at));
}

/* Names that could be read as something else stand in quotes. */
static bool needs_quotes(const char *name, size_t length) {
  size_t letters = 0, digits = 0;
  for (size_t at = 0; at < length; at++) {
    unsigned char code = (unsigned char)name[at];
    bool letter = (code | 32) >= 'a' && (code | 32) <= 'z';
    bool digit = code >= '0' && code <= '9';
    if (!letter && !digit && code != '_' && code < 128) {
      return true;
    }
    if (digit && letters == at - digits) {
      digits++;
    } else if (letter && digits == 0) {
      letters++;
    }
  }
  /* "A1" and "2024" are a cell and a number. "R" and "C" stand for rows and
   * columns in other programs. */
  bool first_digit = length > 0 && name[0] >= '0' && name[0] <= '9';
  bool cell = letters > 0 && letters <= 3 && letters + digits == length && digits > 0;
  bool single = length == 1 && ((name[0] | 32) == 'r' || (name[0] | 32) == 'c');
  Value logical = formula_to_logical(value_text(name, length));
  return length == 0 || first_digit || cell || single || !is_error(logical);
}

void formula_append_sheet(FormulaText *out, const char *name, size_t length) {
  if (!needs_quotes(name, length)) {
    formula_append(out, name, length);
    return;
  }
  formula_append(out, "'", 1);
  for (size_t at = 0; at < length; at++) {
    formula_append(out, name + at, 1);
    if (name[at] == '\'') {
      formula_append(out, "'", 1);
    }
  }
  formula_append(out, "'", 1);
}

static void append_corner(FormulaText *out, int32_t row, int32_t column, bool fixed_row,
                          bool fixed_column) {
  if (column >= 0) {
    formula_append(out, "$", fixed_column);
    formula_append_column(out, column);
  }
  if (row >= 0) {
    formula_append(out, "$", fixed_row);
    append_row(out, row);
  }
}

static void append_cells(FormulaText *out, const FormulaReference *reference) {
  uint32_t flags = reference->flags;
  bool rows = !(flags & FORMULA_WHOLE_COLUMNS), columns = !(flags & FORMULA_WHOLE_ROWS);
  append_corner(out, rows ? reference->row : -1, columns ? reference->column : -1,
                flags & FORMULA_FIXED_ROW, flags & FORMULA_FIXED_COLUMN);
  if (!(flags & FORMULA_ONE_CELL)) {
    formula_append(out, ":", 1);
    append_corner(out, rows ? reference->last_row : -1,
                  columns ? reference->last_column : -1, flags & FORMULA_FIXED_LAST_ROW,
                  flags & FORMULA_FIXED_LAST_COLUMN);
  }
}

/* Where the cells of a reference start after its sheet name. */
static uint32_t cells_start(const FormulaTree *tree, const FormulaToken *token) {
  const FormulaReference *reference = &tree->references[token->reference];
  uint32_t at = token->end;
  if (!reference->sheet_length) {
    return token->start;
  }
  while (at > token->start && tree->text[at - 1] != '!') {
    at--;
  }
  return at;
}

/* Copies the text and lets CHANGE write what stands for each reference. */
typedef enum { KEEP, REPLACE, GONE } Change;

typedef Change (*Changer)(const void *state, const FormulaTree *tree,
                          FormulaReference *reference);

/* Workbook editor deletion rules, specified by Workbook tests/structure-cases.ts.
 * Only direct operands take the identity of their operation. For example, a
 * divisor inside SUM must still report #REF!. Copies and inserts never use these. */
typedef enum { REQUIRED, ZERO, EMPTY_TEXT, DROP_FIRST, DROP_LATER } DeletedInput;

static DeletedInput *deleted_inputs(const FormulaTree *tree, Changer change,
                                    const void *state, FormulaText *out) {
  size_t size = (size_t)tree->reference_count * sizeof(DeletedInput);
  DeletedInput *inputs = formula_allocate(out->arena, size);
  if (!inputs) {
    out->failed = true;
    return NULL;
  }
  memset(inputs, 0, size);
  for (int32_t i = 0; i < tree->node_count; i++) {
    const FormulaNode *node = &tree->nodes[i];
    DeletedInput action = REQUIRED;
    bool allow_empty = false;
    if (node->kind == NODE_BINARY) {
      if (node->mark == '+' || node->mark == '-') {
        action = ZERO;
      }
      if (node->mark == '&') {
        action = EMPTY_TEXT;
      }
    } else if (node->kind == NODE_CALL && node->function) {
      const char *name = node->function->name;
      allow_empty = !strcmp(name, "COUNT");
      if (!strcmp(name, "SUM")) {
        action = ZERO;
      } else if (allow_empty || !strcmp(name, "MIN") || !strcmp(name, "MAX") ||
                 !strcmp(name, "AVERAGE") || !strcmp(name, "MEDIAN") ||
                 !strcmp(name, "PRODUCT")) {
        action = DROP_FIRST;
      }
    }
    if (action == REQUIRED) {
      continue;
    }
    bool kept = false;
    for (int32_t j = node->first; j >= 0; j = tree->nodes[j].next) {
      const FormulaNode *arg = &tree->nodes[j];
      if (arg->kind != NODE_REFERENCE) {
        kept = true;
        continue;
      }
      int32_t ref = arg->as.reference;
      FormulaReference next = tree->references[ref];
      if (change(state, tree, &next) != GONE) {
        kept = true;
      } else if (action != DROP_FIRST) {
        inputs[ref] = action;
      } else if (kept) {
        inputs[ref] = DROP_LATER;
      } else if (allow_empty || arg->next >= 0) {
        /* Keep one error when a required argument list would become empty. */
        inputs[ref] = DROP_FIRST;
      }
    }
  }
  return inputs;
}

static bool rewrite(const FormulaTree *tree, Changer change, const void *state,
                    bool deleting, FormulaText *out) {
  const DeletedInput *inputs = NULL;
  uint32_t copied = 0;
  bool changed = false;
  for (int32_t i = 0; i < tree->token_count; i++) {
    const FormulaToken *token = &tree->tokens[i];
    if (token->kind != FORMULA_TOKEN_REFERENCE) {
      continue;
    }
    FormulaReference next = tree->references[token->reference];
    Change result = change(state, tree, &next);
    if (result == KEEP) {
      continue;
    }
    changed = true;
    if (deleting && result == GONE && !inputs) {
      inputs = deleted_inputs(tree, change, state, out);
      if (!inputs) {
        return true;
      }
    }
    DeletedInput input = inputs ? inputs[token->reference] : REQUIRED;
    if (input == DROP_FIRST || input == DROP_LATER) {
      /* A direct reference can have grouping parentheses. Remove the entire
       * argument, including exactly one separator if a neighbour remains. */
      int32_t left = i, right = i;
      while (left > 0 && right + 1 < tree->token_count &&
             tree->tokens[left - 1].kind == FORMULA_TOKEN_OPEN &&
             tree->tokens[right + 1].kind == FORMULA_TOKEN_CLOSE &&
             !(left >= 2 && tree->tokens[left - 2].kind == FORMULA_TOKEN_FUNCTION)) {
        left--;
        right++;
      }
      if (input == DROP_LATER) {
        left--;
      }
      if (input == DROP_FIRST &&
          tree->tokens[right + 1].kind == FORMULA_TOKEN_ARGUMENT) {
        right++;
      }
      formula_append(out, tree->text + copied, tree->tokens[left].start - copied);
      copied = tree->tokens[right].end;
      i = right;
      continue;
    }
    uint32_t from = result == GONE ? token->start : cells_start(tree, token);
    formula_append(out, tree->text + copied, from - copied);
    if (input == ZERO) {
      formula_append(out, "0", 1);
    } else if (input == EMPTY_TEXT) {
      formula_append(out, "\"\"", 2);
    } else if (result == GONE) {
      formula_append(out, "#REF!", 5);
    } else {
      append_cells(out, &next);
    }
    copied = token->end;
  }
  formula_append(out, tree->text + copied, tree->length - copied);
  return changed;
}

/* ------------------------------------------------------------------------ copies */

typedef struct {
  int32_t rows, columns;
  /* The size of the sheet when references wrap around, otherwise zero. */
  int32_t height, width;
} Distance;

static bool move_by(int32_t *position, int32_t distance, int32_t limit, int32_t wrap) {
  /* Both sides stay far below what 32 bits hold. */
  *position += distance;
  if (wrap) {
    *position = (*position % wrap + wrap) % wrap;
  }
  return *position >= 0 && *position < limit;
}

static Change relocate_reference(const void *state, const FormulaTree *tree,
                                 FormulaReference *reference) {
  const Distance *distance = state;
  FormulaReference before = *reference;
  uint32_t flags = reference->flags;
  bool inside = true;
  (void)tree;
  if (!(flags & FORMULA_WHOLE_COLUMNS)) {
    if (!(flags & FORMULA_FIXED_ROW)) {
      inside = move_by(&reference->row, distance->rows, FORMULA_ROWS, distance->height);
    }
    if (!(flags & FORMULA_FIXED_LAST_ROW)) {
      inside = move_by(&reference->last_row, distance->rows, FORMULA_ROWS,
                       distance->height) &&
               inside;
    }
  }
  if (!(flags & FORMULA_WHOLE_ROWS)) {
    if (!(flags & FORMULA_FIXED_COLUMN)) {
      inside = move_by(&reference->column, distance->columns, FORMULA_COLUMNS,
                       distance->width) &&
               inside;
    }
    if (!(flags & FORMULA_FIXED_LAST_COLUMN)) {
      inside = move_by(&reference->last_column, distance->columns, FORMULA_COLUMNS,
                       distance->width) &&
               inside;
    }
  }
  if (flags & FORMULA_ONE_CELL) {
    inside = reference->row >= 0 && reference->row < FORMULA_ROWS &&
             reference->column >= 0 && reference->column < FORMULA_COLUMNS;
  }
  if (!inside) {
    return GONE;
  }
  bool same =
      reference->row == before.row && reference->column == before.column &&
      ((flags & FORMULA_ONE_CELL) || (reference->last_row == before.last_row &&
                                      reference->last_column == before.last_column));
  return same ? KEEP : REPLACE;
}

void formula_relocate(const FormulaTree *tree, int32_t rows, int32_t columns,
                      FormulaText *out) {
  Distance distance = {rows, columns, 0, 0};
  rewrite(tree, relocate_reference, &distance, false, out);
}

void formula_wrap(const FormulaTree *tree, int32_t rows, int32_t columns,
                  int32_t height, int32_t width, FormulaText *out) {
  Distance distance = {rows, columns, height, width};
  rewrite(tree, relocate_reference, &distance, false, out);
}

/* ------------------------------------------------------------------------- edits */

typedef struct {
  const FormulaEdit *edit;
  bool local;
} Shift;

/* The rest of an interval after an edit. An interval that reaches the end of the
 * sheet keeps reaching it. */
static bool shift_interval(int32_t *first, int32_t *last, const FormulaEdit *edit) {
  int32_t limit = (edit->rows ? FORMULA_ROWS : FORMULA_COLUMNS) - 1;
  int32_t start = edit->start, count = edit->count;
  bool open = *last == limit && *first != limit;
  if (*first >= start) {
    *first = *first + count < start ? start : *first + count;
  }
  if (*last >= start && !open) {
    *last = *last + count < start ? start - 1 : *last + count;
  }
  *last = *last > limit ? limit : *last;
  return *first <= *last;
}

static Change shift_reference(const void *state, const FormulaTree *tree,
                              FormulaReference *reference) {
  const Shift *shift = state;
  const FormulaEdit *edit = shift->edit;
  bool here = shift->local;
  if (reference->sheet_length) {
    if (reference->last_sheet != reference->sheet) {
      return KEEP;
    }
    here =
        formula_compare_text(tree->strings + reference->sheet, reference->sheet_length,
                             edit->name, edit->name_length) == 0;
  }
  if (!here ||
      reference->flags & (edit->rows ? FORMULA_WHOLE_COLUMNS : FORMULA_WHOLE_ROWS)) {
    return KEEP;
  }
  int32_t *first = edit->rows ? &reference->row : &reference->column;
  int32_t *last = edit->rows ? &reference->last_row : &reference->last_column;
  int32_t old_first = *first, old_last = *last;
  if (*first > *last) {
    /* Written backwards, as in B9:B2. */
    int32_t *swap = first;
    first = last;
    last = swap;
  }
  if (!shift_interval(first, last, edit)) {
    return GONE;
  }
  first = edit->rows ? &reference->row : &reference->column;
  last = edit->rows ? &reference->last_row : &reference->last_column;
  return *first == old_first && *last == old_last ? KEEP : REPLACE;
}

bool formula_shift(const FormulaTree *tree, const FormulaEdit *edit, bool local,
                   FormulaText *out) {
  Shift shift = {edit, local};
  return rewrite(tree, shift_reference, &shift, edit->count < 0, out);
}

/* ------------------------------------------------------------------------- names */

bool formula_rename_sheet(const FormulaTree *tree, const char *name, size_t length,
                          const char *next, size_t next_length, FormulaText *out) {
  uint32_t copied = 0;
  bool changed = false;
  for (int32_t i = 0; i < tree->token_count; i++) {
    const FormulaToken *token = &tree->tokens[i];
    if (token->reference < 0) {
      continue;
    }
    const FormulaReference *reference = &tree->references[token->reference];
    const char *first = tree->strings + reference->sheet;
    const char *last = tree->strings + reference->last_sheet;
    if (!reference->sheet_length) {
      continue;
    }
    bool is_first =
        formula_compare_text(first, reference->sheet_length, name, length) == 0;
    bool is_last =
        formula_compare_text(last, reference->last_sheet_length, name, length) == 0;
    if (!is_first && !is_last) {
      continue;
    }
    changed = true;
    formula_append(out, tree->text + copied, token->start - copied);
    copied = token->end;
    if (!next) {
      formula_append(out, "#REF!", 5);
      continue;
    }
    formula_append_sheet(out, is_first ? next : first,
                         is_first ? next_length : reference->sheet_length);
    if (reference->last_sheet != reference->sheet) {
      formula_append(out, ":", 1);
      formula_append_sheet(out, is_last ? next : last,
                           is_last ? next_length : reference->last_sheet_length);
    }
    uint32_t cells = cells_start(tree, token);
    formula_append(out, "!", 1);
    formula_append(out, tree->text + cells, token->end - cells);
  }
  formula_append(out, tree->text + copied, tree->length - copied);
  return changed;
}
