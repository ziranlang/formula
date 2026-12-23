#include "value.h"
#include "reference.h"
#include "axis.h"

#include <math.h>
#include <string.h>

enum { BARE_SHEET_NAME_LIMIT = 160 };

static uint16_t code_at(zx_value text, size_t length, size_t at) {
  return at < length ? (uint16_t)zxv_char_code(text, (double)at) : 0;
}

static bool letter(uint16_t code) {
  return (code >= 'A' && code <= 'Z') || (code >= 'a' && code <= 'z');
}

static bool digit(uint16_t code) {
  return code >= '0' && code <= '9';
}

static bool name_character(uint16_t code) {
  return letter(code) || digit(code) || code == '_' || code == '.';
}

static size_t column_units(uint16_t *letters, size_t length, long column) {
  size_t start = length;
  for (long value = column + 1; value > 0 && start > 0; value = (value - 1) / 26) {
    letters[--start] = (uint16_t)('A' + (value - 1) % 26);
  }
  return start;
}

static bool parse_corner(zx_value text, size_t length, size_t *at,
                         FormulaCorner *corner) {
  size_t position = *at;
  corner->fixed_column = code_at(text, length, position) == '$';
  if (corner->fixed_column) {
    position++;
  }
  long column = 0;
  size_t letters_start = position;
  while (letter(code_at(text, length, position))) {
    column = column * 26 + ((code_at(text, length, position) | 0x20) - 'a' + 1);
    position++;
    if (column > FORMULA_MAX_COLUMNS) {
      return false;
    }
  }
  if (position == letters_start) {
    return false;
  }
  corner->fixed_row = code_at(text, length, position) == '$';
  if (corner->fixed_row) {
    position++;
  }
  long row = 0;
  size_t digits_start = position;
  while (digit(code_at(text, length, position))) {
    row = row * 10 + (code_at(text, length, position) - '0');
    position++;
    if (row > FORMULA_MAX_ROWS) {
      return false;
    }
  }
  if (position == digits_start || row < 1) {
    return false;
  }
  corner->row = row - 1;
  corner->column = column - 1;
  *at = position;
  return true;
}

static size_t skip_string_literal(zx_value text, size_t length, size_t at) {
  at++;
  while (at < length) {
    if (code_at(text, length, at) == '"') {
      if (code_at(text, length, at + 1) != '"') {
        break;
      }
      at++;
    }
    at++;
  }
  return at < length ? at + 1 : at;
}

static bool parse_sheet_prefix(zx_value text, size_t length, size_t *at,
                               FormulaReference *reference) {
  size_t position = *at;
  if (code_at(text, length, position) == '\'') {
    size_t quote = position + 1;
    while (quote < length) {
      if (code_at(text, length, quote) == '\'') {
        if (code_at(text, length, quote + 1) == '\'') {
          quote += 2;
          continue;
        }
        break;
      }
      quote++;
    }
    if (code_at(text, length, quote) != '\'' ||
        code_at(text, length, quote + 1) != '!') {
      return false;
    }
    reference->has_sheet = true;
    reference->quoted_sheet = true;
    reference->sheet_start = position + 1;
    reference->sheet_end = quote;
    *at = quote + 2;
    return true;
  }
  size_t end = position;
  while (end < length && end - position < BARE_SHEET_NAME_LIMIT &&
         name_character(code_at(text, length, end))) {
    end++;
  }
  if (end > position && code_at(text, length, end) == '!' &&
      end - position < BARE_SHEET_NAME_LIMIT) {
    reference->has_sheet = true;
    reference->sheet_start = position;
    reference->sheet_end = end;
    *at = end + 1;
  }
  return true;
}

static bool find_reference(zx_value text, size_t length, size_t from,
                           FormulaReference *reference) {
  size_t at = from;
  while (at < length) {
    if (code_at(text, length, at) == '"') {
      at = skip_string_literal(text, length, at);
      continue;
    }
    if (at > 0) {
      uint16_t before = code_at(text, length, at - 1);
      if (name_character(before) || before == '$' || before == '!') {
        at++;
        continue;
      }
    }
    FormulaReference found = {0};
    size_t position = at;
    bool ok = parse_sheet_prefix(text, length, &position, &found);
    found.corner_start = position;
    if (ok) {
      ok = parse_corner(text, length, &position, &found.first);
    }
    memcpy(&found.second, &found.first, sizeof found.second);
    if (ok && code_at(text, length, position) == ':') {
      size_t look = position + 1;
      FormulaCorner other;
      if (parse_corner(text, length, &look, &other)) {
        memcpy(&found.second, &other, sizeof found.second);
        found.range = true;
        position = look;
      }
    }
    if (ok && (name_character(code_at(text, length, position)) ||
               code_at(text, length, position) == '(')) {
      ok = false;
    }
    if (!ok) {
      at++;
      continue;
    }
    found.start = at;
    found.end = position;
    memcpy(reference, &found, sizeof found);
    return true;
  }
  return false;
}

static bool sheet_matches(zx_value text, size_t length,
                          const FormulaReference *reference, zx_value name) {
  size_t at = reference->sheet_start, matched = 0;
  size_t name_length = (size_t)zxv_length(name);
  while (at < reference->sheet_end) {
    if (matched >= name_length ||
        code_at(text, length, at) != code_at(name, name_length, matched)) {
      return false;
    }
    at += reference->quoted_sheet && code_at(text, length, at) == '\'' ? 2 : 1;
    matched++;
  }
  return matched == name_length;
}

static zx_value units_to_text(const uint16_t *units, size_t length) {
  zx_value result = zxv_string("");
  for (size_t i = 0; i < length; i++) {
    result = zxv_concat(result, zxv_char(units[i]));
  }
  return result;
}

static zx_value moved_corner(const FormulaCorner *corner, double rows, double columns) {
  double moved_column = corner->column + (corner->fixed_column ? 0 : columns);
  double moved_row = corner->row + (corner->fixed_row ? 0 : rows);
  if (!(moved_column >= 0 && moved_column < FORMULA_MAX_COLUMNS && moved_row >= 0 &&
        moved_row < FORMULA_MAX_ROWS)) {
    return zxv_undefined();
  }
  uint16_t text[16];
  size_t length = sizeof text / sizeof text[0];
  size_t start = length;
  for (long value = (long)moved_row + 1; value > 0; value /= 10) {
    text[--start] = (uint16_t)('0' + value % 10);
  }
  if (corner->fixed_row) {
    text[--start] = '$';
  }
  start = column_units(text, start, (long)moved_column);
  if (corner->fixed_column) {
    text[--start] = '$';
  }
  return units_to_text(text + start, length - start);
}

static zx_value zx_formula_find_reference(zx_value text, zx_value offset,
                                          zx_value names) {
  if (!zxv_is_string(text) || !zxv_is_array(names)) {
    zxv_throw(zxv_string(
        "formula.findReference requires text, a start offset and sheet names"));
  }
  text = zxv_to_string(text);
  size_t length = (size_t)zxv_length(text);
  double from = checked_number(
      offset, "bad argument #2 to 'formula.findReference' (number expected, got ");
  FormulaReference reference;
  if (!(from >= 0 && from < (double)length) ||
      !find_reference(text, length, (size_t)from, &reference)) {
    return zxv_null();
  }
  double sheet = -1;
  if (reference.has_sheet) {
    sheet = -2;
    double count = zxv_length(names);
    for (double index = 0; index < count; index++) {
      zx_value name = zxv_get(names, zxv_number(index));
      if (zxv_is_string(name) &&
          sheet_matches(text, length, &reference, zxv_to_string(name))) {
        sheet = index;
        break;
      }
    }
  }
  FormulaCorner *first = &reference.first;
  FormulaCorner *second = &reference.second;
  zx_value result = zxv_object();
  zxv_set(result, zxv_string("start"), zxv_number((double)reference.start));
  zxv_set(result, zxv_string("end"), zxv_number((double)reference.end));
  zxv_set(result, zxv_string("sheet"), zxv_number(sheet));
  zxv_set(result, zxv_string("firstRow"),
          zxv_number((double)(first->row < second->row ? first->row : second->row)));
  zxv_set(result, zxv_string("firstColumn"),
          zxv_number((double)(first->column < second->column ? first->column
                                                             : second->column)));
  zxv_set(result, zxv_string("lastRow"),
          zxv_number((double)(first->row > second->row ? first->row : second->row)));
  zxv_set(result, zxv_string("lastColumn"),
          zxv_number((double)(first->column > second->column ? first->column
                                                             : second->column)));
  return result;
}

static void push(zx_value parts, zx_value text) {
  zxv_set(parts, zxv_number(zxv_length(parts)), text);
}

static zx_value join_parts(zx_value parts, double start, double end) {
  if (end - start == 1) {
    return zxv_get(parts, zxv_number(start));
  }
  double middle = floor((start + end) / 2);
  zx_value left = join_parts(parts, start, middle);
  zx_value right = join_parts(parts, middle, end);
  return zxv_concat(left, right);
}

static double truncate(double value) {
  return value < 0 ? ceil(value) : floor(value);
}

static zx_value zx_formula_relocate(zx_value text, zx_value row_shift,
                                    zx_value column_shift) {
  if (!zxv_is_string(text)) {
    zxv_throw(zxv_string("formula.relocate requires text, rows and columns"));
  }
  text = zxv_to_string(text);
  size_t length = (size_t)zxv_length(text);
  double rows = truncate(checked_number(
      row_shift, "bad argument #2 to 'formula.relocate' (number expected, got "));
  double columns = truncate(checked_number(
      column_shift, "bad argument #3 to 'formula.relocate' (number expected, got "));
  if (code_at(text, length, 0) != '=' || (rows == 0 && columns == 0)) {
    return text;
  }
  zx_value parts = zxv_array();
  size_t at = 0;
  FormulaReference reference;
  while (find_reference(text, length, at, &reference)) {
    push(parts, text_slice(text, at, reference.corner_start));
    zx_value moved = moved_corner(&reference.first, rows, columns);
    if (!zxv_equal(moved, zxv_undefined()) && reference.range) {
      zx_value second = moved_corner(&reference.second, rows, columns);
      if (zxv_equal(second, zxv_undefined())) {
        moved = second;
      } else {
        moved = zxv_concat(zxv_concat(moved, zxv_char(':')), second);
      }
    }
    if (zxv_equal(moved, zxv_undefined())) {
      moved = zxv_string("#REF!");
    }
    push(parts, moved);
    at = reference.end;
  }
  push(parts, text_slice(text, at, length));
  return join_parts(parts, 0, zxv_length(parts));
}

static bool sheet_name_needs_quotes(zx_value name, size_t length) {
  if (length == 0) {
    return false;
  }
  uint16_t first = code_at(name, length, 0);
  if (!letter(first) && first != '_' && first != '.') {
    return true;
  }
  for (size_t at = 1; at < length; at++) {
    if (!name_character(code_at(name, length, at))) {
      return true;
    }
  }
  return false;
}

static zx_value zx_formula_sheet_prefix(zx_value name) {
  if (!zxv_is_string(name)) {
    zxv_throw(zxv_string("formula.sheetPrefix requires a sheet name"));
  }
  name = zxv_to_string(name);
  size_t length = (size_t)zxv_length(name);
  if (!sheet_name_needs_quotes(name, length)) {
    return zxv_concat(name, zxv_char('!'));
  }
  zx_value parts = zxv_array();
  push(parts, zxv_char('\''));
  size_t start = 0;
  for (size_t at = 0; at < length; at++) {
    if (code_at(name, length, at) == '\'') {
      push(parts, text_slice(name, start, at + 1));
      push(parts, zxv_char('\''));
      start = at + 1;
    }
  }
  push(parts, text_slice(name, start, length));
  push(parts, zxv_string("'!"));
  return join_parts(parts, 0, zxv_length(parts));
}

static zx_value zx_formula_column_name(zx_value value) {
  double column = checked_number(
      value, "bad argument #1 to 'formula.columnName' (number expected, got ");
  if (!(column >= 0 && column < FORMULA_MAX_COLUMNS)) {
    return zxv_string("");
  }
  uint16_t letters[16];
  size_t length = sizeof letters / sizeof letters[0];
  size_t start = column_units(letters, length, (long)column);
  return units_to_text(letters + start, length - start);
}

/* Walk over earlier arguments, ignoring nested calls and quoted text. */
static enum FormulaInput argument_kind(zx_value text, size_t length, size_t at) {
  int depth = 0, quote = 0;
  while (at) {
    int ch = code_at(text, length, --at);
    if (quote) {
      if (ch == quote) {
        quote = 0;
      }
    } else if (ch == 39 || ch == '"') {
      quote = ch;
    } else if (ch == ')' || ch == '}') {
      depth++;
    } else if (ch == '(' || ch == '{') {
      if (!depth) {
        if (ch != '(') {
          return REQUIRED_INPUT;
        }
        while (at && code_at(text, length, at - 1) <= ' ') {
          at--;
        }
        char name[32];
        size_t start = at;
        while (start && name_character(code_at(text, length, start - 1))) {
          start--;
        }
        if (at - start >= sizeof name) {
          return REQUIRED_INPUT;
        }
        for (size_t i = start; i < at; ++i) {
          name[i - start] = (char)(code_at(text, length, i) | 32);
        }
        name[at - start] = 0;
        return formula_input_kind(name);
      }
      depth--;
    }
  }
  return REQUIRED_INPUT;
}

/* Remove one delimiter along with a list input. A preceding deletion may
   already have consumed the separator on the left. */
static const char *deleted_input(zx_value text, size_t length, size_t from,
                                 FormulaReference *ref) {
  size_t left = ref->start, right = ref->end;
  while (left && code_at(text, length, left - 1) <= ' ') {
    left--;
  }
  while (right < length && code_at(text, length, right) <= ' ') {
    right++;
  }
  int a = left ? code_at(text, length, left - 1) : 0;
  int b = code_at(text, length, right);
  bool first = a == '(' || a == ',' || a == ';';
  bool last = b == ')' || b == ',' || b == ';' || !b;
  bool add_left = a == '+' || a == '-';
  if (add_left) {
    size_t previous = left - 1;
    while (previous && code_at(text, length, previous - 1) <= ' ') {
      previous--;
    }
    int ch = previous ? code_at(text, length, previous - 1) : 0;
    /* A unary sign (as in A1/-A2) does not make this an additive term. */
    if (!name_character(ch) && ch != ')' && ch != '%' && ch != '"' && ch < 128) {
      return "#REF!";
    }
  }
  bool add_right = b == '+' || b == '-';
  if ((add_left &&
       (last || add_right || b == '&' || b == '=' || b == '<' || b == '>')) ||
      (add_right && (first || a == '=' || a == '<' || a == '>' || a == '&'))) {
    return "0";
  }
  if ((a == '&' && (last || b == '&')) || (b == '&' && (first || a == '='))) {
    return "\"\"";
  }
  if (!first || !last) {
    return "#REF!";
  }
  enum FormulaInput kind = argument_kind(text, length, left);
  if (kind == SUM_INPUT) {
    return "0";
  }
  if (kind == LIST_INPUT || kind == COUNT_INPUT) {
    if (a != '(' && left > from) {
      ref->start = left - 1;
      return "";
    }
    if (b == ',' || b == ';') {
      ref->end = right + 1;
      return "";
    }
    if (kind == COUNT_INPUT) {
      return "";
    }
  }
  return "#REF!";
}

/* Structural edits move absolute coordinates too. Use the parsed corners in
   source order, including their $ markers, rather than the selection bounds. */
static zx_value edit_references(zx_value text, zx_value target, zx_value replacement,
                                bool local, bool rows, int start, int count) {
  text = zxv_to_string(text);
  target = zxv_to_string(target);
  size_t length = (size_t)zxv_length(text);
  if (code_at(text, length, 0) != '=') {
    return text;
  }
  zx_value parts = zxv_array();
  size_t from = 0, scan = 1;
  FormulaReference ref;
  while (find_reference(text, length, scan, &ref)) {
    scan = ref.end;
    if (ref.has_sheet ? !sheet_matches(text, length, &ref, target) : !local) {
      continue;
    }
    if (!count) {
      push(parts, text_slice(text, from, ref.start));
      bool removed = zxv_equal(replacement, zxv_null());
      push(parts, removed ? zxv_string("#REF!") : replacement);
      from = removed ? ref.end : ref.corner_start;
      continue;
    }
    int a = rows ? ref.first.row : ref.first.column;
    int b = rows ? ref.second.row : ref.second.column;
    if (a < start && b < start) {
      continue;
    }
    if (!formula_shift_interval(&a, &b, start, count) ||
        a >= (rows ? FORMULA_MAX_ROWS : FORMULA_MAX_COLUMNS) ||
        b >= (rows ? FORMULA_MAX_ROWS : FORMULA_MAX_COLUMNS)) {
      const char *value = count < 0 ? deleted_input(text, length, from, &ref) : "#REF!";
      push(parts, text_slice(text, from, ref.start));
      push(parts, zxv_string(value));
    } else {
      if (rows) {
        ref.first.row = a;
        ref.second.row = b;
      } else {
        ref.first.column = a;
        ref.second.column = b;
      }
      push(parts, text_slice(text, from, ref.corner_start));
      push(parts, moved_corner(&ref.first, 0, 0));
      if (ref.range) {
        push(parts, zxv_char(':'));
        push(parts, moved_corner(&ref.second, 0, 0));
      }
    }
    from = ref.end;
  }
  if (!from) {
    return text;
  }
  push(parts, text_slice(text, from, length));
  return join_parts(parts, 0, zxv_length(parts));
}

static zx_value rewrite_sheet(zx_value text, zx_value target, zx_value name) {
  if (!zxv_is_string(text) || !zxv_is_string(target)) {
    zxv_throw(zxv_string("formula.rewriteSheet requires text and a sheet name"));
  }
  zx_value prefix =
      zxv_equal(name, zxv_null()) ? zxv_null() : zx_formula_sheet_prefix(name);
  return edit_references(text, target, prefix, false, false, 0, 0);
}

static zx_value shift_references(zx_value text, zx_value target, zx_value edit) {
  if (!zxv_is_string(text) || !zxv_is_string(target) || !zxv_truth(edit)) {
    zxv_throw(
        zxv_string("formula.shiftReferences requires text, a sheet name and an edit"));
  }
  zx_value local = zxv_get(edit, zxv_string("local"));
  zx_value rows = zxv_get(edit, zxv_string("rows"));
  zx_value first = zxv_get(edit, zxv_string("start"));
  zx_value delta = zxv_get(edit, zxv_string("count"));
  if (!zxv_equal(zxv_typeof(local), zxv_string("boolean")) ||
      !zxv_equal(zxv_typeof(rows), zxv_string("boolean")) || !zxv_is_number(first) ||
      !zxv_is_number(delta)) {
    zxv_throw(
        zxv_string("formula.shiftReferences requires local, rows, start and count"));
  }
  double start = zxv_as_number(first), count = zxv_as_number(delta);
  int limit = zxv_truth(rows) ? FORMULA_MAX_ROWS : FORMULA_MAX_COLUMNS;
  if (!(start >= 0 && start < limit && count >= start - limit &&
        count <= limit - start) ||
      floor(start) != start || floor(count) != count) {
    zxv_throw(zxv_string("formula.shiftReferences requires an in-bounds integer edit"));
  }
  if (!count) {
    return zxv_to_string(text);
  }
  return edit_references(text, target, zxv_undefined(), zxv_truth(local),
                         zxv_truth(rows), (int)start, (int)count);
}

static void zx_module_init(void) {
  zxv_type_source(
      "export interface CellReference { start: number; end: number; sheet: "
      "number; firstRow: number; firstColumn: number; lastRow: number; "
      "lastColumn: number; }\n"
      "export interface AxisEdit { local: boolean; rows: boolean; start: "
      "number; count: number; }\n"
      "export declare const findReference: (text: string, from: number, "
      "sheetNames: string[]) => CellReference | null;\n"
      "export declare const relocate: (text: string, rows: number, columns: "
      "number) => string;\n"
      "export declare const sheetPrefix: (name: string) => string;\n"
      "export declare const columnName: (column: number) => string;\n"
      "export declare const rewriteSheet: (text: string, target: string, name: "
      "string | null) => string;\n"
      "export declare const shiftReferences: (text: string, target: string, "
      "edit: AxisEdit) => string;\n");
  zxv_export(
      "findReference", zxv_callback(zx_formula_find_reference));
  zxv_export("relocate", zxv_callback(zx_formula_relocate));
  zxv_export("sheetPrefix", zxv_callback(zx_formula_sheet_prefix));
  zxv_export("columnName", zxv_callback(zx_formula_column_name));
  zxv_export("rewriteSheet", zxv_callback(rewrite_sheet));
  zxv_export("shiftReferences", zxv_callback(shift_references));
}
