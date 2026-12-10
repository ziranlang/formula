#include "ziran_formula.h"

#include <stdlib.h>
#include <string.h>

enum { BARE_SHEET_NAME_LIMIT = 160 };

typedef struct {
  uint16_t *text;
  size_t length, capacity;
} Buffer;

static uint16_t code_at(const uint16_t *text, size_t length, size_t at) {
  return at < length ? text[at] : 0;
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

static void append(Buffer *buffer, const uint16_t *text, size_t length) {
  if (buffer->length + length > buffer->capacity) {
    size_t capacity = buffer->capacity ? buffer->capacity : 64;
    while (capacity < buffer->length + length) {
      capacity *= 2;
    }
    uint16_t *grown = realloc(buffer->text, capacity * sizeof *grown);
    if (!grown) {
      free(buffer->text);
      zx_error("formula: out of memory");
    }
    buffer->text = grown;
    buffer->capacity = capacity;
  }
  if (length) {
    memcpy(buffer->text + buffer->length, text, length * sizeof *text);
  }
  buffer->length += length;
}

static void append_ascii(Buffer *buffer, const char *text) {
  for (; *text; text++) {
    uint16_t code = (unsigned char)*text;
    append(buffer, &code, 1);
  }
}

static size_t column_units(uint16_t *letters, size_t length, long column) {
  size_t start = length;
  for (long value = column + 1; value > 0 && start > 0; value = (value - 1) / 26) {
    letters[--start] = (uint16_t)('A' + (value - 1) % 26);
  }
  return start;
}

static void append_column_name(Buffer *buffer, long column) {
  uint16_t letters[16];
  size_t length = sizeof letters / sizeof letters[0];
  size_t start = column_units(letters, length, column);
  append(buffer, letters + start, length - start);
}

static bool parse_corner(const uint16_t *text, size_t length, size_t *at,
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

static size_t skip_string_literal(const uint16_t *text, size_t length, size_t at) {
  at++;
  while (at < length) {
    if (text[at] == '"') {
      if (code_at(text, length, at + 1) != '"') {
        break;
      }
      at++;
    }
    at++;
  }
  return at < length ? at + 1 : at;
}

static bool parse_sheet_prefix(const uint16_t *text, size_t length, size_t *at,
                               FormulaReference *reference) {
  size_t position = *at;
  if (text[position] == '\'') {
    size_t quote = position + 1;
    while (quote < length) {
      if (text[quote] == '\'') {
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
  while (end < length && name_character(text[end])) {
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

bool formula_find_reference(const uint16_t *text, size_t length, size_t from,
                            FormulaReference *reference) {
  size_t at = from;
  while (at < length) {
    if (text[at] == '"') {
      at = skip_string_literal(text, length, at);
      continue;
    }
    if (at > 0) {
      uint16_t before = text[at - 1];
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
    found.second = found.first;
    if (ok && code_at(text, length, position) == ':') {
      size_t look = position + 1;
      FormulaCorner other;
      if (parse_corner(text, length, &look, &other)) {
        found.second = other;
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
    *reference = found;
    return true;
  }
  return false;
}

bool formula_sheet_matches(const uint16_t *text, const FormulaReference *reference,
                           const uint16_t *name, size_t name_length) {
  size_t at = reference->sheet_start, matched = 0;
  while (at < reference->sheet_end) {
    if (matched >= name_length || text[at] != name[matched]) {
      return false;
    }
    at += reference->quoted_sheet && text[at] == '\'' ? 2 : 1;
    matched++;
  }
  return matched == name_length;
}

static bool append_moved_corner(Buffer *buffer, FormulaCorner corner, long rows,
                                long columns) {
  long column = corner.column + (corner.fixed_column ? 0 : columns);
  long row = corner.row + (corner.fixed_row ? 0 : rows);
  if (column < 0 || column >= FORMULA_MAX_COLUMNS || row < 0 ||
      row >= FORMULA_MAX_ROWS) {
    return false;
  }
  if (corner.fixed_column) {
    append_ascii(buffer, "$");
  }
  append_column_name(buffer, column);
  if (corner.fixed_row) {
    append_ascii(buffer, "$");
  }
  uint16_t digits[8];
  size_t start = sizeof digits / sizeof digits[0];
  for (long value = row + 1; value > 0; value /= 10) {
    digits[--start] = (uint16_t)('0' + value % 10);
  }
  append(buffer, digits + start, sizeof digits / sizeof digits[0] - start);
  return true;
}

static ZxValue find_reference(ZxRuntime *r, ZxValue self, const ZxValue *args,
                              size_t count) {
  (void)self;
  if (count < 3 || args[0].type != ZX_STRING || args[2].type != ZX_ARRAY) {
    zx_error("formula.findReference requires text, a start offset and sheet names");
  }
  const uint16_t *text = args[0].heap->text;
  size_t length = args[0].heap->length;
  double from = zx_check_number(args, count, 1, "formula.findReference");
  FormulaReference reference;
  if (from < 0 || from >= (double)length ||
      !formula_find_reference(text, length, (size_t)from, &reference)) {
    return zx_null();
  }
  double sheet = -1;
  if (reference.has_sheet) {
    sheet = -2;
    ZxHeap *names = args[2].heap;
    for (size_t index = 0; index < names->length; index++) {
      ZxValue name = names->items[index];
      if (name.type == ZX_STRING &&
          formula_sheet_matches(text, &reference, name.heap->text, name.heap->length)) {
        sheet = (double)index;
        break;
      }
    }
  }
  FormulaCorner first = reference.first, second = reference.second;
  ZxValue keys[] = {zx_utf8(r, "start"),       zx_utf8(r, "end"),
                    zx_utf8(r, "sheet"),       zx_utf8(r, "firstRow"),
                    zx_utf8(r, "firstColumn"), zx_utf8(r, "lastRow"),
                    zx_utf8(r, "lastColumn")};
  ZxValue items[] = {
      zx_number((double)reference.start),
      zx_number((double)reference.end),
      zx_number(sheet),
      zx_number((double)(first.row < second.row ? first.row : second.row)),
      zx_number((double)(first.column < second.column ? first.column : second.column)),
      zx_number((double)(first.row > second.row ? first.row : second.row)),
      zx_number((double)(first.column > second.column ? first.column : second.column))};
  return zx_object(r, keys, items, sizeof keys / sizeof keys[0]);
}

static ZxValue relocate(ZxRuntime *r, ZxValue self, const ZxValue *args, size_t count) {
  (void)self;
  if (count < 3 || args[0].type != ZX_STRING) {
    zx_error("formula.relocate requires text, rows and columns");
  }
  const uint16_t *text = args[0].heap->text;
  size_t length = args[0].heap->length;
  long rows = (long)zx_check_number(args, count, 1, "formula.relocate");
  long columns = (long)zx_check_number(args, count, 2, "formula.relocate");
  if (code_at(text, length, 0) != '=' || (rows == 0 && columns == 0)) {
    return args[0];
  }
  Buffer out = {0};
  size_t at = 0;
  FormulaReference reference;
  while (formula_find_reference(text, length, at, &reference)) {
    append(&out, text + at, reference.corner_start - at);
    size_t mark = out.length;
    bool moved = append_moved_corner(&out, reference.first, rows, columns);
    if (moved && reference.range) {
      append_ascii(&out, ":");
      moved = append_moved_corner(&out, reference.second, rows, columns);
    }
    if (!moved) {
      out.length = mark;
      append_ascii(&out, "#REF!");
    }
    at = reference.end;
  }
  append(&out, text + at, length - at);
  ZxValue result = zx_string(r, out.text, out.length);
  free(out.text);
  return result;
}

static bool sheet_name_needs_quotes(const uint16_t *name, size_t length) {
  if (length == 0) {
    return false;
  }
  if (!letter(name[0]) && name[0] != '_' && name[0] != '.') {
    return true;
  }
  for (size_t at = 1; at < length; at++) {
    if (!name_character(name[at])) {
      return true;
    }
  }
  return false;
}

static ZxValue sheet_prefix(ZxRuntime *r, ZxValue self, const ZxValue *args,
                            size_t count) {
  (void)self;
  if (count < 1 || args[0].type != ZX_STRING) {
    zx_error("formula.sheetPrefix requires a sheet name");
  }
  const uint16_t *name = args[0].heap->text;
  size_t length = args[0].heap->length;
  Buffer out = {0};
  if (sheet_name_needs_quotes(name, length)) {
    append_ascii(&out, "'");
    for (size_t at = 0; at < length; at++) {
      if (name[at] == '\'') {
        append_ascii(&out, "'");
      }
      append(&out, name + at, 1);
    }
    append_ascii(&out, "'");
  } else {
    append(&out, name, length);
  }
  append_ascii(&out, "!");
  ZxValue result = zx_string(r, out.text, out.length);
  free(out.text);
  return result;
}

static ZxValue column_name(ZxRuntime *r, ZxValue self, const ZxValue *args,
                           size_t count) {
  (void)self;
  double column = zx_check_number(args, count, 0, "formula.columnName");
  if (column < 0 || column >= FORMULA_MAX_COLUMNS) {
    return zx_utf8(r, "");
  }
  uint16_t letters[16];
  size_t length = sizeof letters / sizeof letters[0];
  size_t start = column_units(letters, length, (long)column);
  return zx_string(r, letters + start, length - start);
}

void zx_formula_reference_register(ZxRuntime *r) {
  zx_register_native(r, "formula.findReference", find_reference);
  zx_register_native(r, "formula.relocate", relocate);
  zx_register_native(r, "formula.sheetPrefix", sheet_prefix);
  zx_register_native(r, "formula.columnName", column_name);
}
