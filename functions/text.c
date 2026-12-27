#include "functions.h"

#include "../../text/case.h"
#include "../../text/regex.h"
#include "../../text/unicode.h"
#include "../../text/ziran_text.h"

/* Text functions, OpenFormula 6.20. Positions count characters. Functions ending
 * in B count the bytes of UTF-8. */

/* More text than any cell needs. Keeps REPT from filling the memory. */
enum { TEXT_LIMIT = FORMULA_RESULT_LIMIT };

/* -------------------------------------------------------------------- characters */

int32_t count_codes(const char *text, size_t length) {
  int32_t count = 0;
  for (size_t at = 0; at < length;) {
    next_code(text, length, &at);
    count++;
  }
  return count;
}

void append_code(FormulaText *out, unsigned code) {
  unsigned char bytes[4];
  formula_append(out, (const char *)bytes, zx_text_utf8_sequence(code, bytes));
}

void append_value(FormulaText *out, Value text) {
  formula_append(out, text.as.text, text.length);
}

Value finish_text(const FormulaText *out) {
  if (out->failed) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  return out->length > TEXT_LIMIT ? bad_value()
                                  : value_text(out->text ? out->text : "", out->length);
}

static FormulaText new_text(const Call *call) {
  FormulaText out = {call->context->arena, NULL, 0, 0, false};
  return out;
}

/* The byte where the character after COUNT others starts, or the end. */
static size_t skip_codes(const Value *text, size_t at, double count) {
  while (count >= 1 && at < text->length) {
    next_code(text->as.text, text->length, &at);
    count--;
  }
  return at;
}

/* The start of the character that a byte position falls into. */
static size_t whole_code(const Value *text, double position, bool after) {
  size_t at = position < text->length ? (size_t)position : text->length;
  while (at > 0 && at < text->length &&
         ((unsigned char)text->as.text[at] & 0xc0) == 0x80) {
    at += after ? 1 : (size_t)-1;
  }
  return at;
}

static Value slice(const Value *text, size_t from, size_t to) {
  return value_text(text->as.text + from, to > from ? to - from : 0);
}

/* Windows-1252, the character set of CHAR and CODE. These are the codes from 128
 * to 159 as the Unicode Consortium maps them. */
static const uint16_t windows[] = {
    0x20ac, 0x81,   0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021,
    0x02c6, 0x2030, 0x0160, 0x2039, 0x0152, 0x8d,   0x017d, 0x8f,
    0x90,   0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014,
    0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0x9d,   0x017e, 0x0178};

static Value run_char(Call *call) {
  double number = floor(number_at(call, 0));
  FormulaText out = new_text(call);
  if (!(number >= 1 && number <= 255)) {
    return bad_value();
  }
  unsigned code = (unsigned)number;
  append_code(&out, code >= 128 && code < 160 ? windows[code - 128] : code);
  return finish_text(&out);
}

static Value run_code(Call *call) {
  const Value *text = &call->args[0];
  size_t at = 0;
  if (text->length == 0) {
    return bad_value();
  }
  unsigned code = next_code(text->as.text, text->length, &at);
  for (unsigned i = 0; i < 32; i++) {
    if (windows[i] == code) {
      return value_number(128 + i);
    }
  }
  return value_number(code < 256 ? code : '?');
}

static Value run_unichar(Call *call) {
  double number = floor(number_at(call, 0));
  FormulaText out = new_text(call);
  if (!(number >= 1 && number <= 0x10ffff) || (number >= 0xd800 && number <= 0xdfff)) {
    return bad_value();
  }
  append_code(&out, (unsigned)number);
  return finish_text(&out);
}

static Value run_unicode(Call *call) {
  size_t at = 0;
  return call->args[0].length == 0 ? bad_value()
                                   : value_number(next_code(call->args[0].as.text,
                                                            call->args[0].length, &at));
}

/* -------------------------------------------------------------------- parts */

static Value run_len(Call *call) {
  return value_number(count_codes(call->args[0].as.text, call->args[0].length));
}

static Value run_lenb(Call *call) {
  return value_number(call->args[0].length);
}

static Value run_left(Call *call) {
  double count = floor(number_or(call, 1, 1));
  const Value *text = &call->args[0];
  return count < 0 ? bad_value() : slice(text, 0, skip_codes(text, 0, count));
}

static Value run_leftb(Call *call) {
  double count = floor(number_or(call, 1, 1));
  const Value *text = &call->args[0];
  return count < 0 ? bad_value() : slice(text, 0, whole_code(text, count, false));
}

static Value run_right(Call *call) {
  double count = floor(number_or(call, 1, 1));
  const Value *text = &call->args[0];
  double skipped = count_codes(text->as.text, text->length) - count;
  return count < 0 ? bad_value()
                   : slice(text, skip_codes(text, 0, skipped), text->length);
}

static Value run_rightb(Call *call) {
  double count = floor(number_or(call, 1, 1));
  const Value *text = &call->args[0];
  double from = text->length > count ? text->length - count : 0;
  return count < 0 ? bad_value()
                   : slice(text, whole_code(text, from, true), text->length);
}

static Value run_mid(Call *call) {
  double start = floor(number_at(call, 1)), count = floor(number_at(call, 2));
  const Value *text = &call->args[0];
  if (!(start >= 1 && count >= 0)) {
    return bad_value();
  }
  size_t from = skip_codes(text, 0, start - 1);
  return slice(text, from, skip_codes(text, from, count));
}

static Value run_midb(Call *call) {
  double start = floor(number_at(call, 1)), count = floor(number_at(call, 2));
  const Value *text = &call->args[0];
  if (!(start >= 1 && count >= 0)) {
    return bad_value();
  }
  return slice(text, whole_code(text, start - 1, true),
               whole_code(text, start - 1 + count, false));
}

static Value replace(Call *call, size_t from, size_t to) {
  const Value *text = &call->args[0];
  FormulaText out = new_text(call);
  formula_append(&out, text->as.text, from);
  append_value(&out, call->args[3]);
  if (to < text->length) {
    formula_append(&out, text->as.text + to, text->length - to);
  }
  return finish_text(&out);
}

static Value run_replace(Call *call) {
  double start = floor(number_at(call, 1)), count = floor(number_at(call, 2));
  if (!(start >= 1 && count >= 0)) {
    return bad_value();
  }
  size_t from = skip_codes(&call->args[0], 0, start - 1);
  return replace(call, from, skip_codes(&call->args[0], from, count));
}

static Value run_replaceb(Call *call) {
  double start = floor(number_at(call, 1)), count = floor(number_at(call, 2));
  const Value *text = &call->args[0];
  if (!(start >= 1 && count >= 0)) {
    return bad_value();
  }
  size_t from = whole_code(text, start - 1, false);
  size_t to = whole_code(text, start - 1 + count, true);
  return replace(call, from, to > from ? to : from);
}

/* -------------------------------------------------------------------- searching */

/* The byte where NEEDLE starts at or after FROM, or -1. */
static int64_t find_text(const Value *text, const Value *needle, size_t from) {
  for (size_t at = from; at + needle->length <= text->length; at++) {
    if (memcmp(text->as.text + at, needle->as.text, needle->length) == 0) {
      return (int64_t)at;
    }
  }
  return -1;
}

static Value position_of(Call *call, bool wild, bool bytes) {
  const Value *needle = &call->args[0], *text = &call->args[1];
  double start = floor(number_or(call, 2, 1));
  double length =
      bytes ? text->length : (double)count_codes(text->as.text, text->length);
  if (!(start >= 1 && start <= length + 1)) {
    return bad_value();
  }
  size_t from =
      bytes ? whole_code(text, start - 1, true) : skip_codes(text, 0, start - 1);
  int64_t found = wild ? find_pattern(text->as.text, text->length, needle->as.text,
                                      needle->length, from, false)
                       : find_text(text, needle, from);
  if (found < 0) {
    return bad_value();
  }
  return value_number(
      1 + (bytes ? (double)found : (double)count_codes(text->as.text, (size_t)found)));
}

static Value run_find(Call *call) {
  return position_of(call, false, false);
}

static Value run_findb(Call *call) {
  return position_of(call, false, true);
}

static Value run_search(Call *call) {
  return position_of(call, true, false);
}

static Value run_searchb(Call *call) {
  return position_of(call, true, true);
}

static Value run_substitute(Call *call) {
  const Value *text = &call->args[0], *old = &call->args[1];
  double wanted = floor(number_or(call, 3, 0)), seen = 0;
  if (given(call, 3) && wanted < 1) {
    return bad_value();
  }
  if (old->length == 0) {
    return *text;
  }
  FormulaText out = new_text(call);
  size_t copied = 0;
  for (int64_t at = find_text(text, old, 0); at >= 0;
       at = find_text(text, old, (size_t)at + old->length)) {
    seen++;
    if (wanted == 0 || seen == wanted) {
      formula_append(&out, text->as.text + copied, (size_t)at - copied);
      append_value(&out, call->args[2]);
      copied = (size_t)at + old->length;
    }
    if (seen == wanted) {
      break;
    }
  }
  formula_append(&out, text->as.text + copied, text->length - copied);
  return finish_text(&out);
}

/* ------------------------------------------------------------------------ case */

/* Full Unicode casing works on UTF-16. */
static Value change_case(Call *call, bool upper) {
  const Value *text = &call->args[0];
  FormulaArena *arena = call->context->arena;
  uint16_t *units = formula_allocate(arena, ((size_t)text->length + 1) * 8);
  if (!units) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  size_t count = 0, at = 0;
  while (at < text->length) {
    unsigned code = next_code(text->as.text, text->length, &at);
    count += zx_text_utf16_sequence(code, units + count);
  }
  uint16_t *cased = units + count;
  size_t used = zx_text_case_utf16(units, count, cased, upper, ZX_TEXT_CASE_DEFAULT);
  FormulaText out = new_text(call);
  for (size_t i = 0; i < used;) {
    append_code(&out, zx_text_next_point(cased, used, &i));
  }
  return finish_text(&out);
}

static Value run_lower(Call *call) {
  return change_case(call, false);
}

static Value run_upper(Call *call) {
  return change_case(call, true);
}

static bool is_letter(unsigned code) {
  return zx_text_is_alnum(code) && !zx_text_is_decimal(code);
}

static Value run_proper(Call *call) {
  const Value *text = &call->args[0];
  FormulaText out = new_text(call);
  bool inside = false;
  for (size_t at = 0; at < text->length;) {
    unsigned code = next_code(text->as.text, text->length, &at);
    if (inside || !is_letter(code)) {
      append_code(&out, fold_code(code));
    } else {
      uint16_t units[4];
      size_t used = zx_text_write_case(units, code, 1);
      for (size_t i = 0; i < used;) {
        append_code(&out, zx_text_next_point(units, used, &i));
      }
    }
    inside = is_letter(code);
  }
  return finish_text(&out);
}

static Value run_exact(Call *call) {
  const Value *a = &call->args[0], *b = &call->args[1];
  return value_logical(a->length == b->length &&
                       memcmp(a->as.text, b->as.text, a->length) == 0);
}

static Value run_clean(Call *call) {
  const Value *text = &call->args[0];
  FormulaText out = new_text(call);
  for (size_t at = 0; at < text->length; at++) {
    if ((unsigned char)text->as.text[at] >= 32) {
      formula_append(&out, text->as.text + at, 1);
    }
  }
  return finish_text(&out);
}

static Value run_trim(Call *call) {
  const Value *text = &call->args[0];
  FormulaText out = new_text(call);
  bool gap = false;
  for (size_t at = 0; at < text->length; at++) {
    if (text->as.text[at] == ' ') {
      gap = out.length > 0;
      continue;
    }
    formula_append(&out, " ", gap);
    formula_append(&out, text->as.text + at, 1);
    gap = false;
  }
  return finish_text(&out);
}

static Value run_rept(Call *call) {
  const Value *text = &call->args[0];
  double count = floor(number_at(call, 1));
  FormulaText out = new_text(call);
  if (!(count >= 0 && count * text->length <= TEXT_LIMIT)) {
    return bad_value();
  }
  for (double i = 0; i < count && text->length; i++) {
    append_value(&out, *text);
  }
  return finish_text(&out);
}

/* Katakana from U+FF61 on in half width, and the full forms they stand for. */
static const uint16_t katakana[] = {
    0x3002, 0x300c, 0x300d, 0x3001, 0x30fb, 0x30f2, 0x30a1, 0x30a3, 0x30a5,
    0x30a7, 0x30a9, 0x30e3, 0x30e5, 0x30e7, 0x30c3, 0x30fc, 0x30a2, 0x30a4,
    0x30a6, 0x30a8, 0x30aa, 0x30ab, 0x30ad, 0x30af, 0x30b1, 0x30b3, 0x30b5,
    0x30b7, 0x30b9, 0x30bb, 0x30bd, 0x30bf, 0x30c1, 0x30c4, 0x30c6, 0x30c8,
    0x30ca, 0x30cb, 0x30cc, 0x30cd, 0x30ce, 0x30cf, 0x30d2, 0x30d5, 0x30d8,
    0x30db, 0x30de, 0x30df, 0x30e0, 0x30e1, 0x30e2, 0x30e4, 0x30e6, 0x30e8,
    0x30e9, 0x30ea, 0x30eb, 0x30ec, 0x30ed, 0x30ef, 0x30f3, 0x309b, 0x309c};

enum { KATAKANA = sizeof katakana / sizeof *katakana };

enum { VOICED = 0xff9e, HALF_VOICED = 0xff9f };

/* Which marks a sound can carry: 0 none, 1 voiced, 2 half-voiced too. */
static int sound_marks(unsigned full) {
  if (full >= 0x30cf && full <= 0x30db && (full - 0x30cf) % 3 == 0) {
    return 2;
  }
  bool k_to_t = (full >= 0x30ab && full <= 0x30c1 && full % 2 == 1) ||
                (full >= 0x30c4 && full <= 0x30c8 && full % 2 == 0);
  return k_to_t || full == 0x30a6;
}

static unsigned marked_sound(unsigned full, unsigned mark) {
  return full == 0x30a6 ? 0x30f4 : full + (mark == VOICED ? 1 : 2);
}

static void append_half(FormulaText *out, unsigned code) {
  if (code >= 0xff01 && code <= 0xff5e) {
    append_code(out, code - 0xfee0);
    return;
  }
  if (code == 0x3000) {
    append_code(out, ' ');
    return;
  }
  for (unsigned i = 0; i < KATAKANA; i++) {
    int marks = sound_marks(katakana[i]);
    if (katakana[i] == code) {
      append_code(out, 0xff61 + i);
      return;
    }
    for (int mark = 0; mark < marks; mark++) {
      if (marked_sound(katakana[i], VOICED + (unsigned)mark) == code) {
        append_code(out, 0xff61 + i);
        append_code(out, VOICED + (unsigned)mark);
        return;
      }
    }
  }
  append_code(out, code);
}

static Value run_asc(Call *call) {
  const Value *text = &call->args[0];
  FormulaText out = new_text(call);
  for (size_t at = 0; at < text->length;) {
    append_half(&out, next_code(text->as.text, text->length, &at));
  }
  return finish_text(&out);
}

static Value run_jis(Call *call) {
  const Value *text = &call->args[0];
  FormulaText out = new_text(call);
  for (size_t at = 0; at < text->length;) {
    unsigned code = next_code(text->as.text, text->length, &at);
    if (code == ' ') {
      code = 0x3000;
    } else if (code > ' ' && code < 0x7f) {
      code += 0xfee0;
    } else if (code >= 0xff61 && code < 0xff61 + KATAKANA) {
      code = katakana[code - 0xff61];
      size_t ahead = at;
      unsigned mark =
          at < text->length ? next_code(text->as.text, text->length, &ahead) : 0;
      if (mark >= VOICED && mark < VOICED + (unsigned)sound_marks(code)) {
        code = marked_sound(code, mark);
        at = ahead;
      }
    }
    append_code(&out, code);
  }
  return finish_text(&out);
}

/* -------------------------------------------------------------------- numbers */

static Value formatted(Call *call, Value value, const char *format, size_t length) {
  return formula_format(call->context->arena, &value, format, length,
                        call->context->from_1904, NULL);
}

/* A number with DECIMALS places and the code before and after the digits. */
static Value fixed_number(Call *call, bool grouped, bool money) {
  double places = truncate(number_or(call, 1, 2));
  double value = round_half_up(number_at(call, 0), places);
  char code[320] = "";
  int length = 0;
  if (places > 127) {
    return bad_value();
  }
  for (int part = 0; part < (money ? 2 : 1); part++) {
    const char *before = !money ? "" : part ? ";($" : "$";
    const char *digits = grouped ? "#,##0" : "0";
    for (; *before; before++) {
      code[length++] = *before;
    }
    for (; *digits; digits++) {
      code[length++] = *digits;
    }
    for (int i = 0; i < places; i++) {
      if (i == 0) {
        code[length++] = '.';
      }
      code[length++] = '0';
    }
    if (part) {
      code[length++] = ')';
    }
  }
  return formatted(call, value_number(value), code, (size_t)length);
}

static Value run_fixed(Call *call) {
  return fixed_number(call, !logical_or(call, 2, false), false);
}

static Value run_dollar(Call *call) {
  return fixed_number(call, true, true);
}

static Value run_text(Call *call) {
  Value value = call->args[0];
  const Value *format = &call->args[1];
  if (value.kind == FORMULA_EMPTY) {
    value = value_number(0);
  }
  if (format->length == 0) {
    return value.kind == FORMULA_NUMBER ? value_text("", 0)
                                        : formula_to_text(call->context, value);
  }
  if (value.kind == FORMULA_TEXT) {
    Value number = formula_to_number(call->context, value);
    if (!is_error(number) &&
        formula_format_kind(format->as.text, format->length) != FORMULA_FORMAT_TEXT) {
      value = number;
    }
  }
  return formatted(call, value, format->as.text, format->length);
}

static Value run_value(Call *call) {
  const Value *value = &call->args[0];
  return value->kind == FORMULA_LOGICAL ? *value
                                        : formula_to_number(call->context, *value);
}

/* NUMBERVALUE reads digits with other marks, OpenFormula 6.20.13. */
static Value run_numbervalue(Call *call) {
  const Value *text = &call->args[0];
  char digits[400];
  size_t count = 0;
  char point = given(call, 1) && call->args[1].length ? call->args[1].as.text[0] : '.';
  bool grouped = given(call, 2) && call->args[2].length;
  char comma = grouped ? call->args[2].as.text[0] : 0;
  bool after = false;
  int percents = 0;
  for (size_t at = 0; at < text->length; at++) {
    char mark = text->as.text[at];
    if (mark == ' ' || (mark >= '\t' && mark <= '\r')) {
      continue;
    }
    if (mark == '%') {
      percents++;
      continue;
    }
    if (percents || count >= sizeof digits - 1) {
      return bad_value();
    }
    if (mark == point) {
      if (after) {
        return bad_value();
      }
      after = true;
      digits[count++] = '.';
    } else if (grouped && mark == comma) {
      if (after) {
        return bad_value();
      }
    } else if (strchr("0123456789+-eE", mark)) {
      digits[count++] = mark;
    } else {
      return bad_value();
    }
  }
  if (count == 0) {
    return percents ? bad_value() : value_number(0);
  }
  Value number = formula_to_number(call->context, value_text(digits, count));
  for (int i = 0; i < percents && !is_error(number); i++) {
    number.as.number /= 100;
  }
  return number;
}

/* Roman numerals with the pairs each form allows, OpenFormula 6.20.19. Form 4 is
 * the shortest. */
static const struct {
  int value, form;
  const char *letters;
} romans[] = {
    {1000, 0, "M"}, {999, 4, "IM"}, {995, 3, "VM"}, {990, 2, "XM"}, {950, 1, "LM"},
    {900, 0, "CM"}, {500, 0, "D"},  {499, 4, "ID"}, {495, 3, "VD"}, {490, 2, "XD"},
    {450, 1, "LD"}, {400, 0, "CD"}, {100, 0, "C"},  {99, 2, "IC"},  {95, 1, "VC"},
    {90, 0, "XC"},  {50, 0, "L"},   {49, 2, "IL"},  {45, 1, "VL"},  {40, 0, "XL"},
    {10, 0, "X"},   {9, 0, "IX"},   {5, 0, "V"},    {4, 0, "IV"},   {1, 0, "I"}};

static Value run_roman(Call *call) {
  double number = floor(number_at(call, 0));
  double form = 0;
  if (given(call, 1)) {
    Value value = call->args[1];
    form = value.kind == FORMULA_LOGICAL ? (value.as.logical ? 0 : 4) : 0;
    if (value.kind != FORMULA_LOGICAL) {
      value = formula_to_number(call->context, value);
      if (is_error(value)) {
        return value;
      }
      form = floor(value.as.number);
    }
  }
  if (!(number >= 0 && number < 4000 && form >= 0 && form <= 4)) {
    return bad_value();
  }
  FormulaText out = new_text(call);
  int rest = (int)number;
  for (size_t i = 0; i < sizeof romans / sizeof *romans; i++) {
    while (romans[i].form <= form && rest >= romans[i].value) {
      formula_append(&out, romans[i].letters, strlen(romans[i].letters));
      rest -= romans[i].value;
    }
  }
  return finish_text(&out);
}

static Value run_arabic(Call *call) {
  const Value *text = &call->args[0];
  static const char letters[] = "IVXLCDM";
  static const int values[] = {1, 5, 10, 50, 100, 500, 1000};
  double total = 0;
  int largest = 0;
  size_t start = 0, end = text->length;
  while (start < end && text->as.text[start] == ' ') {
    start++;
  }
  while (end > start && text->as.text[end - 1] == ' ') {
    end--;
  }
  bool negative = start < end && text->as.text[start] == '-';
  start += negative;
  if (end - start > 255 || (negative && start == end)) {
    return bad_value();
  }
  for (size_t at = end; at > start; at--) {
    char letter = text->as.text[at - 1];
    if (letter >= 'a' && letter <= 'z') {
      letter = (char)(letter - 32);
    }
    const char *known = letter ? strchr(letters, letter) : NULL;
    if (!known) {
      return bad_value();
    }
    int value = values[known - letters];
    /* A smaller letter before a larger one takes away. */
    total += value < largest ? -value : value;
    largest = value > largest ? value : largest;
  }
  return value_number(negative ? -total : total);
}

/* ------------------------------------------------------------------------ joining */

typedef struct {
  FormulaText out;
  Context *context;
  /* The texts between the parts, used in turn. */
  const Matrix *marks;
  int32_t parts;
  bool skip_empty;
  int error;
} Joining;

static bool join_value(void *state, const Value *value, bool direct) {
  Joining *joining = state;
  Value text = formula_to_text(joining->context, *value);
  (void)direct;
  if (is_error(text)) {
    joining->error = text.error;
    return false;
  }
  if (joining->skip_empty && text.length == 0) {
    return true;
  }
  if (joining->marks && joining->parts > 0) {
    int32_t count = joining->marks->rows * joining->marks->columns;
    Value mark = formula_to_text(joining->context,
                                 joining->marks->values[(joining->parts - 1) % count]);
    if (is_error(mark)) {
      joining->error = mark.error;
      return false;
    }
    append_value(&joining->out, mark);
  }
  joining->parts++;
  append_value(&joining->out, text);
  return joining->out.length <= TEXT_LIMIT;
}

static Value finish_joining(const Joining *joining) {
  return joining->error ? value_error(joining->error) : finish_text(&joining->out);
}

static Value run_concat(Call *call) {
  Joining joining = {new_text(call), call->context, NULL, 0, false, 0};
  each_value(call, 0, call->count, join_value, &joining);
  return finish_joining(&joining);
}

static Value run_textjoin(Call *call) {
  Value marks = formula_as_matrix(call->context,
                                  given(call, 0) ? call->args[0] : value_text("", 0));
  if (is_error(marks)) {
    return marks;
  }
  Joining joining = {
      new_text(call), call->context, marks.as.matrix, 0, call->args[1].as.logical, 0};
  if (joining.skip_empty) {
    each_value(call, 2, call->count, join_value, &joining);
    return finish_joining(&joining);
  }
  /* Empty cells count here, which the common way of reading leaves out. */
  for (int i = 2; i < call->count && !joining.error; i++) {
    Value part = call->args[i].kind == FORMULA_MISSING ? value_empty() : call->args[i];
    part = formula_as_matrix(call->context, part);
    if (is_error(part)) {
      return part;
    }
    size_t count = (size_t)part.as.matrix->rows * (size_t)part.as.matrix->columns;
    for (size_t j = 0; j < count; j++) {
      if (!join_value(&joining, &part.as.matrix->values[j], false)) {
        break;
      }
    }
  }
  return finish_joining(&joining);
}

/* ---------------------------------------------------------------------- splitting */

/* One or more texts that separate others. */
typedef struct {
  const Value *marks;
  size_t count;
  bool fold;
} Separators;

static bool same_at(const Value *text, size_t at, const Value *mark, bool fold,
                    size_t *end) {
  if (!fold) {
    *end = at + mark->length;
    return *end <= text->length &&
           memcmp(text->as.text + at, mark->as.text, mark->length) == 0;
  }
  size_t in = 0;
  while (in < mark->length) {
    if (at >= text->length ||
        fold_code(next_code(text->as.text, text->length, &at)) !=
            fold_code(next_code(mark->as.text, mark->length, &in))) {
      return false;
    }
  }
  *end = at;
  return true;
}

/* The separator at AT. Of several that fit the longest counts. */
static bool separator_at(const Separators *separators, const Value *text, size_t at,
                         size_t *end) {
  bool found = false;
  for (size_t i = 0; i < separators->count; i++) {
    Value mark = separators->marks[i];
    size_t stop;
    if (mark.length &&
        same_at(text, at, &mark, separators->fold, &stop) && (!found || stop > *end)) {
      *end = stop;
      found = true;
    }
  }
  return found;
}

static int read_separators(Call *call, int index, bool fold, Separators *separators) {
  Value marks = formula_as_matrix(call->context, call->args[index]);
  if (is_error(marks)) {
    return marks.error;
  }
  /* Convert each delimiter once, including errors in referenced cells. */
  const Matrix *matrix = marks.as.matrix;
  size_t count = (size_t)matrix->rows * matrix->columns;
  Value *values = formula_allocate(call->context->arena, count * sizeof *values);
  if (!values) {
    return FORMULA_ERROR_MEMORY;
  }
  for (size_t i = 0; i < count; i++) {
    values[i] = formula_to_text(call->context, matrix->values[i]);
    if (is_error(values[i])) {
      return values[i].error;
    }
  }
  *separators = (Separators){values, count, fold};
  return FORMULA_ERROR_NONE;
}

/* Microsoft Support, TEXTBEFORE and TEXTAFTER. Negative instances count
 * from the end. An out-of-bounds instance is distinct from a missing match. */
static Value beside(Call *call, bool after) {
  const Value *text = &call->args[0];
  double wanted = truncate(number_or(call, 2, 1));
  bool to_end = number_or(call, 4, 0) != 0;
  Separators separators;
  int error = read_separators(call, 1, number_or(call, 3, 0) != 0, &separators);
  if (error) {
    return value_error(error);
  }
  if (wanted == 0) {
    return bad_value();
  }
  if (!text->length) {
    return *text;
  }
  if (fabs(wanted) > count_codes(text->as.text, text->length)) {
    return bad_value();
  }
  if (separators.count == 1 && !separators.marks[0].length) {
    bool all = (wanted > 0) == after;
    return all ? *text : value_text("", 0);
  }
  double total = 0, seen = 0;
  size_t start = 0, end = 0;
  bool found = false;
  for (int pass = wanted < 0 ? 0 : 1; pass < 2 && !found; pass++) {
    seen = 0;
    for (size_t at = 0; at < text->length;) {
      size_t stop;
      if (!separator_at(&separators, text, at, &stop)) {
        next_code(text->as.text, text->length, &at);
        continue;
      }
      seen++;
      if (pass && seen == (wanted < 0 ? total + wanted + 1 : wanted)) {
        start = at;
        end = stop;
        found = true;
        break;
      }
      at = stop;
    }
    total = pass ? total : seen;
  }
  if (!found && to_end && fabs(wanted) == seen + 1) {
    start = wanted < 0 ? 0 : text->length;
    end = start;
    found = true;
  }
  if (!found) {
    return given(call, 5) ? call->args[5] : value_error(FORMULA_ERROR_MISSING);
  }
  return after ? slice(text, end, text->length) : slice(text, 0, start);
}

static Value run_textbefore(Call *call) {
  return beside(call, false);
}

static Value run_textafter(Call *call) {
  return beside(call, true);
}

static Value run_textsplit(Call *call) {
  const Value *text = &call->args[0];
  FormulaArena *arena = call->context->arena;
  bool fold = number_or(call, 4, 0) != 0, skip_empty = logical_or(call, 3, false);
  Separators columns = {NULL, 0, fold}, rows = columns;
  int error = given(call, 1) ? read_separators(call, 1, fold, &columns) : 0;
  if (!error && given(call, 2)) {
    error = read_separators(call, 2, fold, &rows);
  }
  if (error || (!columns.marks && !rows.marks)) {
    return value_error(error ? error : FORMULA_ERROR_VALUE);
  }
  /* No text has more parts than characters and one. */
  size_t room = (size_t)text->length + 1;
  Value *parts = formula_allocate(arena, room * sizeof *parts);
  int32_t *row_of = formula_allocate(arena, room * sizeof *row_of);
  if (!parts || !row_of) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  size_t count = 0, start = 0;
  int32_t row = 0, wide = 1, width = 0;
  for (size_t at = 0; at <= text->length;) {
    size_t stop = at;
    bool last = at == text->length;
    bool new_row = !last && rows.marks && separator_at(&rows, text, at, &stop);
    bool cut =
        new_row || (!last && columns.marks && separator_at(&columns, text, at, &stop));
    if (!cut && !last) {
      next_code(text->as.text, text->length, &at);
      continue;
    }
    if (!(skip_empty && at == start)) {
      parts[count] = slice(text, start, at);
      row_of[count++] = row;
      width++;
      wide = width > wide ? width : wide;
    }
    if (new_row && !(skip_empty && width == 0)) {
      row++;
      width = 0;
    }
    if (last) {
      break;
    }
    start = at = stop;
  }
  if (skip_empty && width == 0 && row > 0) {
    row--;
  }
  Matrix *matrix = formula_matrix(arena, row + 1, wide);
  if (!matrix) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  Value filler = given(call, 5) ? call->args[5] : value_error(FORMULA_ERROR_MISSING);
  for (size_t i = 0; i < (size_t)(row + 1) * (size_t)wide; i++) {
    matrix->values[i] = filler;
  }
  int32_t column = 0;
  for (size_t i = 0; i < count; i++) {
    column = i > 0 && row_of[i] == row_of[i - 1] ? column + 1 : 0;
    matrix->values[(size_t)row_of[i] * (size_t)wide + (size_t)column] = parts[i];
  }
  return value_matrix(matrix);
}

/* Microsoft Support, Excel REGEXTEST, REGEXEXTRACT and REGEXREPLACE.
 * Keep the original subject for anchors. Try one character boundary at a time
 * so failed starts also count against the work budget. */
typedef struct {
  const Value *text;
  ZxRegex *program;
  ZxRegexMatch match;
  size_t at;
  int remaining;
  FormulaError error;
} RegexSearch;

static FormulaError regex_error(ZxRegexError error) {
  return error == ZX_REGEX_NO_MEMORY ? FORMULA_ERROR_MEMORY : FORMULA_ERROR_VALUE;
}

static bool regex_next(RegexSearch *search) {
  const Value *text = search->text;
  ZxRegexMatch *match = &search->match;
  while (search->at <= text->length) {
    int found = zx_regex_search(search->program, text->as.text, text->length,
                                search->at, 1, 0, match);
    search->remaining -= match->steps;
    if (match->error || search->remaining < 0) {
      search->error = regex_error(match->error);
      return false;
    }
    if (found) {
      /* The shared matcher works in bytes. Never return a partial character. */
      for (int i = 0; i <= search->program->group_count; i++) {
        int start = match->start[i], end = match->end[i];
        if (start >= 0 &&
            (end < start || whole_code(text, start, false) != (size_t)start ||
             whole_code(text, end, false) != (size_t)end)) {
          search->error = FORMULA_ERROR_VALUE;
          return false;
        }
      }
      if (match->end[0] > match->start[0]) {
        search->at = match->end[0];
        return true;
      }
    }
    if (search->at == text->length) {
      search->at++;
    } else {
      next_code(text->as.text, text->length, &search->at);
    }
    if (found) {
      return true;
    }
  }
  return false;
}

static Value regex_group(const RegexSearch *search, int group) {
  int start = search->match.start[group];
  return start < 0 ? value_text("", 0)
                   : slice(search->text, start, search->match.end[group]);
}

/* Count first for exact array allocation and occurrences relative to the end. */
static int regex_count(RegexSearch *search) {
  int count = 0;
  while (regex_next(search)) {
    count++;
  }
  search->at = 0;
  return count;
}

static Value regex_extract(Call *call, RegexSearch *search) {
  double mode = number_or(call, 2, 0);
  if (mode != 0 && mode != 1 && mode != 2) {
    return bad_value();
  }
  int count = 0;
  if (mode == 1) {
    count = regex_count(search);
  } else if (regex_next(search)) {
    if (mode == 0) {
      return regex_group(search, 0);
    }
    count = search->program->group_count;
  }
  if (search->error) {
    return value_error(search->error);
  }
  if (!count) {
    return value_error(FORMULA_ERROR_MISSING);
  }
  Matrix *result = formula_matrix(call->context->arena, 1, count);
  if (!result) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  for (int i = 0; i < count; i++) {
    if (mode == 1 && !regex_next(search)) {
      return value_error(search->error);
    }
    result->values[i] = regex_group(search, mode == 1 ? 0 : i + 1);
  }
  return value_matrix(result);
}

static bool regex_expand(FormulaText *out, RegexSearch *search,
                         const Value *replacement) {
  const char *s = replacement->as.text;
  size_t length = replacement->length;
  for (size_t at = 0; at < length;) {
    if (--search->remaining < 0 || out->length > TEXT_LIMIT || out->failed) {
      return false;
    }
    if (s[at] != '$' || at + 1 == length) {
      size_t start = at++;
      while (at < length && s[at] != '$') {
        at++;
      }
      formula_append(out, s + start, at - start);
    } else if (s[at + 1] == '$') {
      formula_append(out, "$", 1);
      at += 2;
    } else if (s[at + 1] >= '0' && s[at + 1] <= '9') {
      int group = 0;
      at++;
      while (at < length && s[at] >= '0' && s[at] <= '9') {
        group = group * 10 + s[at++] - '0';
        if (group > search->program->group_count || --search->remaining < 0) {
          return false;
        }
      }
      append_value(out, regex_group(search, group));
    } else {
      formula_append(out, s + at++, 1);
    }
  }
  return out->length <= TEXT_LIMIT && !out->failed;
}

static Value regex_replace(Call *call, RegexSearch *search) {
  double occurrence = number_or(call, 3, 0);
  if (occurrence != truncate(occurrence)) {
    return bad_value();
  }
  if (occurrence < 0) {
    occurrence += regex_count(search) + 1;
    if (search->error) {
      return value_error(search->error);
    }
    if (occurrence <= 0) {
      return *search->text;
    }
  }
  FormulaText out = new_text(call);
  size_t copied = 0;
  int index = 0;
  while (regex_next(search)) {
    index++;
    if (occurrence && index != occurrence) {
      continue;
    }
    append_value(&out, slice(search->text, copied, search->match.start[0]));
    if (!regex_expand(&out, search, &call->args[2])) {
      return out.failed ? value_error(FORMULA_ERROR_MEMORY) : bad_value();
    }
    copied = search->match.end[0];
    if (occurrence) {
      break;
    }
  }
  if (search->error) {
    return value_error(search->error);
  }
  append_value(&out, slice(search->text, copied, search->text->length));
  return finish_text(&out);
}

/* The byte matcher accepts stray quantifiers and unknown escapes as literals.
 * Reject those here so a malformed Excel pattern cannot silently edit text. */
static bool regex_syntax(const Value *pattern) {
  ZxRegexParser parser = {0};
  parser.pat = pattern->as.text;
  parser.len = pattern->length;
  bool atom = false, in_class = false;
  size_t first = 0;
  while (parser.pos < parser.len) {
    char c = parser.pat[parser.pos];
    if (c == '\\') {
      if (++parser.pos == parser.len) {
        return false;
      }
      char escape = parser.pat[parser.pos++];
      if (((escape >= 'A' && escape <= 'Z') || (escape >= 'a' && escape <= 'z')) &&
          !strchr(in_class ? "dDwWsSnrtfvax" : "dDwWsSnrtfvaxAZbB", escape)) {
        return false;
      }
      atom = !escape || !strchr("AZbB", escape);
    } else if (in_class) {
      if (c == ']' && parser.pos > first) {
        in_class = false;
        atom = true;
      }
      parser.pos++;
    } else if (c == '[') {
      in_class = true;
      first = ++parser.pos;
      if (first < parser.len && parser.pat[first] == '^') {
        first++;
      }
    } else if (c == '(') {
      atom = false;
      parser.pos++;
      if (parser.pos < parser.len && parser.pat[parser.pos] == '?') {
        parser.pos++;
        if (parser.pos == parser.len || parser.pat[parser.pos++] != ':') {
          return false;
        }
      }
    } else {
      int min, max;
      if (zx_regex_repeat_bounds(&parser, &min, &max)) {
        if (!atom) {
          return false;
        }
        if (parser.pos < parser.len && parser.pat[parser.pos] == '?') {
          parser.pos++;
        }
        atom = false;
      } else {
        atom = c != '|' && c != '^' && c != '$';
        parser.pos++;
      }
    }
  }
  return !in_class;
}

static Value regex_run(Call *call, int case_index) {
  double fold = number_or(call, case_index, 0);
  const Value *pattern = &call->args[1];
  if ((fold != 0 && fold != 1) || call->args[0].length > TEXT_LIMIT ||
      pattern->length > TEXT_LIMIT || !regex_syntax(pattern) ||
      (case_index == 4 && call->args[2].length > TEXT_LIMIT)) {
    return bad_value();
  }
  RegexSearch search = {0};
  search.text = &call->args[0];
  search.remaining = 8 * TEXT_LIMIT;
  ZxRegexError error;
  search.program = zx_regex_compile(pattern->as.text, pattern->length,
                                    fold ? ZX_REGEX_IGNORECASE : 0, &error);
  if (!search.program) {
    return value_error(regex_error(error));
  }
  for (int i = 0; i < search.program->node_count; i++) {
    const ZxRegexNode *node = &search.program->nodes[i];
    if (node->op == ZX_REGEX_OP_BACKREF && node->group > search.program->group_count) {
      zx_regex_free(search.program);
      return bad_value();
    }
  }
  Value result;
  if (case_index == 2) {
    bool found = regex_next(&search);
    result = search.error ? value_error(search.error) : value_logical(found);
  } else {
    result =
        case_index == 3 ? regex_extract(call, &search) : regex_replace(call, &search);
  }
  zx_regex_free(search.program);
  return result;
}

static Value run_regextest(Call *call) {
  return regex_run(call, 2);
}

static Value run_regexextract(Call *call) {
  return regex_run(call, 3);
}

static Value run_regexreplace(Call *call) {
  return regex_run(call, 4);
}

/* ----------------------------------------------------------------------------- web */

static Value run_encodeurl(Call *call) {
  const Value *text = &call->args[0];
  static const char hex[] = "0123456789ABCDEF";
  FormulaText out = new_text(call);
  for (size_t at = 0; at < text->length; at++) {
    unsigned char code = (unsigned char)text->as.text[at];
    bool plain = (code >= '0' && code <= '9') || (code >= 'A' && code <= 'Z') ||
                 (code >= 'a' && code <= 'z') ||
                 (code && strchr("!$&'()*+,-./:;=@_~", code));
    char escaped[3] = {'%', hex[code >> 4], hex[code & 15]};
    if (plain) {
      formula_append(&out, text->as.text + at, 1);
    } else {
      formula_append(&out, escaped, 3);
    }
  }
  return finish_text(&out);
}

const FormulaFunction formula_text_functions[] = {
    {"ARABIC", "s", run_arabic, NULL, false},
    {"ASC", "s", run_asc, NULL, false},
    {"CHAR", "n", run_char, NULL, false},
    {"CLEAN", "s", run_clean, NULL, false},
    {"CODE", "s", run_code, NULL, false},
    {"CONCAT", "*r", run_concat, NULL, false},
    {"CONCATENATE", "*r", run_concat, NULL, false},
    {"DBCS", "s", run_jis, NULL, false},
    {"DOLLAR", "n|n", run_dollar, NULL, false},
    {"ENCODEURL", "s", run_encodeurl, NULL, false},
    {"EXACT", "ss", run_exact, NULL, false},
    {"FIND", "ss|n", run_find, NULL, false},
    {"FINDB", "ss|n", run_findb, NULL, false},
    {"FIXED", "n|nb", run_fixed, NULL, false},
    {"JIS", "s", run_jis, NULL, false},
    {"LEFT", "s|n", run_left, NULL, false},
    {"LEFTB", "s|n", run_leftb, NULL, false},
    {"LEN", "s", run_len, NULL, false},
    {"LENB", "s", run_lenb, NULL, false},
    {"LOWER", "s", run_lower, NULL, false},
    {"MID", "snn", run_mid, NULL, false},
    {"MIDB", "snn", run_midb, NULL, false},
    {"NUMBERVALUE", "s|ss", run_numbervalue, NULL, false},
    {"PROPER", "s", run_proper, NULL, false},
    {"REGEXEXTRACT", "ss|nn", run_regexextract, NULL, false},
    {"REGEXREPLACE", "sss|nn", run_regexreplace, NULL, false},
    {"REGEXTEST", "ss|n", run_regextest, NULL, false},
    {"REPLACE", "snns", run_replace, NULL, false},
    {"REPLACEB", "snns", run_replaceb, NULL, false},
    {"REPT", "sn", run_rept, NULL, false},
    {"RIGHT", "s|n", run_right, NULL, false},
    {"RIGHTB", "s|n", run_rightb, NULL, false},
    {"ROMAN", "n|v", run_roman, NULL, false},
    {"SEARCH", "ss|n", run_search, NULL, false},
    {"SEARCHB", "ss|n", run_searchb, NULL, false},
    {"SUBSTITUTE", "sss|n", run_substitute, NULL, false},
    {"TEXT", "vs", run_text, NULL, false},
    {"TEXTAFTER", "sr|nnne", run_textafter, NULL, false},
    {"TEXTBEFORE", "sr|nnne", run_textbefore, NULL, false},
    {"TEXTJOIN", "rb*r", run_textjoin, NULL, false},
    {"TEXTSPLIT", "s|rrbne", run_textsplit, NULL, false},
    {"TRIM", "s", run_trim, NULL, false},
    {"UNICHAR", "n", run_unichar, NULL, false},
    {"UNICODE", "s", run_unicode, NULL, false},
    {"UPPER", "s", run_upper, NULL, false},
    {"VALUE", "v", run_value, NULL, false},
    {NULL, NULL, NULL, NULL, false}};
