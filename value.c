#include "internal.h"

#include "../math/digits.h"
#include "../text/case.h"
#include "../text/ziran_text.h"
#include "dates.h"
#include "functions/functions.h"

/* ------------------------------------------------------------------- memory */

struct FormulaBlock {
  FormulaBlock *below;
  size_t size, used;
};

enum { BLOCK_BYTES = 16384, ALIGNMENT = 8 };

/* The header takes a whole number of alignment units. */
#define BLOCK_HEADER ((sizeof(FormulaBlock) + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT)

void *formula_allocate(FormulaArena *arena, size_t size) {
  if (size > SIZE_MAX / 2) {
    return NULL;
  }
  size = (size + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
  FormulaBlock *block = arena->top;
  if (!block || block->size - block->used < size) {
    size_t room = size > BLOCK_BYTES ? size : BLOCK_BYTES;
    FormulaBlock *next = room > FORMULA_MEMORY || arena->total > FORMULA_MEMORY - room
                             ? NULL
                             : malloc(BLOCK_HEADER + room);
    if (!next) {
      return NULL;
    }
    next->below = block;
    next->size = room;
    next->used = 0;
    arena->top = block = next;
    arena->total += room;
  }
  void *result = (unsigned char *)block + BLOCK_HEADER + block->used;
  block->used += size;
  return result;
}

FormulaMark formula_mark(const FormulaArena *arena) {
  FormulaMark mark = {arena->top, arena->top ? arena->top->used : 0};
  return mark;
}

void formula_release(FormulaArena *arena, FormulaMark mark) {
  /* One block stays for the next calculation. */
  while (arena->top && arena->top != mark.block) {
    FormulaBlock *below = arena->top->below;
    if (!below && !mark.block && arena->top->size == BLOCK_BYTES) {
      arena->top->used = 0;
      return;
    }
    arena->total -= arena->top->size;
    free(arena->top);
    arena->top = below;
  }
  if (arena->top) {
    arena->top->used = mark.used;
  }
}

void formula_arena_free(FormulaArena *arena) {
  while (arena->top) {
    FormulaBlock *below = arena->top->below;
    free(arena->top);
    arena->top = below;
  }
  arena->total = 0;
}

/* ------------------------------------------------------------------- errors */

static const char *const error_texts[FORMULA_ERROR_COUNT] = {
    "",      "#NULL!", "#DIV/0!",       "#VALUE!",    "#REF!",    "#NAME?",
    "#NUM!", "#N/A",   "#UNSUPPORTED!", "#CIRCULAR!", "#MEMORY!", "#CALC!"};

const char *formula_error_text(FormulaError error) {
  return (unsigned)error < FORMULA_ERROR_COUNT ? error_texts[error] : "#VALUE!";
}

FormulaError formula_error_from(const char *text, size_t length) {
  for (int error = 1; error < FORMULA_ERROR_COUNT; error++) {
    const char *known = error_texts[error];
    size_t at = 0;
    while (at < length && known[at]) {
      char letter = text[at];
      if (letter >= 'a' && letter <= 'z') {
        letter = (char)(letter - 32);
      }
      if (letter != known[at]) {
        break;
      }
      at++;
    }
    if (at == length && !known[at]) {
      return (FormulaError)error;
    }
  }
  return FORMULA_ERROR_NONE;
}

/* --------------------------------------------------------------- conversions */

int formula_number_text(double value, char text[FORMULA_NUMBER_TEXT]) {
  int out = 0;
  if (value == 0 || value - value != 0) {
    text[out++] = '0';
    text[out] = 0;
    return out;
  }
  if (value < 0) {
    text[out++] = '-';
    value = -value;
  }
  char digits[18];
  int point;
  int count = ziran_shortest_digits(value, digits, &point);
  if (point < -3 || point > 17) {
    text[out++] = digits[0];
    if (count > 1) {
      text[out++] = '.';
      for (int i = 1; i < count; i++) {
        text[out++] = digits[i];
      }
    }
    int exponent = point - 1;
    text[out++] = 'E';
    text[out++] = exponent < 0 ? '-' : '+';
    exponent = exponent < 0 ? -exponent : exponent;
    if (exponent >= 100) {
      text[out++] = (char)('0' + exponent / 100);
    }
    text[out++] = (char)('0' + exponent / 10 % 10);
    text[out++] = (char)('0' + exponent % 10);
  } else if (point <= 0) {
    text[out++] = '0';
    text[out++] = '.';
    for (int i = point; i < 0; i++) {
      text[out++] = '0';
    }
    for (int i = 0; i < count; i++) {
      text[out++] = digits[i];
    }
  } else {
    for (int i = 0; i < count || i < point; i++) {
      if (i == point) {
        text[out++] = '.';
      }
      text[out++] = i < count ? digits[i] : '0';
    }
  }
  text[out] = 0;
  return out;
}

Value formula_copy_text(FormulaArena *arena, const char *text, size_t length) {
  char *copy = formula_allocate(arena, length + 1);
  if (!copy) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  memcpy(copy, text, length);
  copy[length] = 0;
  return value_text(copy, length);
}

FormulaCalendar formula_calendar(const Context *context) {
  FormulaCalendar calendar = {1970, context->from_1904};
  if (context->host->now) {
    FormulaDate date;
    double now = context->host->now(context->host->state);
    if (formula_date(now, false, &date)) {
      calendar.year = date.year;
    }
  }
  return calendar;
}

Value formula_to_number(Context *context, Value value) {
  switch (value.kind) {
  case FORMULA_NUMBER:
  case FORMULA_ERROR:
    return value;
  case FORMULA_LOGICAL:
    return value_number(value.as.logical ? 1 : 0);
  case FORMULA_TEXT: {
    FormulaTyped typed;
    if (!formula_read_number(value.as.text, value.length, formula_calendar(context),
                             &typed)) {
      return value_error(FORMULA_ERROR_VALUE);
    }
    return value_number(typed.value);
  }
  case FORMULA_EMPTY:
  case FORMULA_MISSING:
    return value_number(0);
  default:
    return value_error(FORMULA_ERROR_VALUE);
  }
}

Value formula_to_text(Context *context, Value value) {
  char text[FORMULA_NUMBER_TEXT];
  switch (value.kind) {
  case FORMULA_TEXT:
  case FORMULA_ERROR:
    return value;
  case FORMULA_NUMBER: {
    int length = formula_number_text(value.as.number, text);
    return formula_copy_text(context->arena, text, (size_t)length);
  }
  case FORMULA_LOGICAL:
    return value.as.logical ? value_text("TRUE", 4) : value_text("FALSE", 5);
  case FORMULA_EMPTY:
  case FORMULA_MISSING:
    return value_text("", 0);
  default:
    return value_error(FORMULA_ERROR_VALUE);
  }
}

static bool is_word(const Value *value, const char *upper) {
  size_t length = strlen(upper);
  if (value->length != length) {
    return false;
  }
  for (size_t i = 0; i < length; i++) {
    if ((value->as.text[i] & ~32) != upper[i]) {
      return false;
    }
  }
  return true;
}

Value formula_to_logical(Value value) {
  switch (value.kind) {
  case FORMULA_LOGICAL:
  case FORMULA_ERROR:
    return value;
  case FORMULA_NUMBER:
    return value_logical(value.as.number != 0);
  case FORMULA_TEXT:
    if (is_word(&value, "TRUE") || is_word(&value, "FALSE")) {
      return value_logical(value.length == 4);
    }
    return value_error(FORMULA_ERROR_VALUE);
  case FORMULA_EMPTY:
  case FORMULA_MISSING:
    return value_logical(false);
  default:
    return value_error(FORMULA_ERROR_VALUE);
  }
}

/* --------------------------------------------------------------- comparison */

/* A letter without its marks and case, so that text sorts as people expect.
 * Latin letters up to U+017F map to their base letter. */
static const char latin_1[] = "aaaaaaaceeeeiiiidnooooo*ouuuuyts"
                              "aaaaaaaceeeeiiiidnooooo/ouuuuyty";
static const char latin_a[] =
    "aaaaaaccccccccddddeeeeeeeeeegggggggghhhhiiiiiiiiiiiijjkkkllllllllllnnnnnnnnn"
    "oooooooorrrrrrssssssssttttttuuuuuuuuuuuuwwyyyzzzzzzs";

static unsigned base_letter(unsigned code) {
  if (code < 0x80) {
    return code >= 'A' && code <= 'Z' ? code + 32 : code;
  }
  if (code >= 0xc0 && code <= 0xff && code != 0xd7 && code != 0xf7) {
    return (unsigned char)latin_1[code - 0xc0];
  }
  if (code >= 0x100 && code < 0x100 + sizeof latin_a - 1) {
    return (unsigned char)latin_a[code - 0x100];
  }
  if ((code >= 0x391 && code <= 0x3a9) || (code >= 0x410 && code <= 0x42f)) {
    return code + 32;
  }
  return code >= 0x400 && code <= 0x40f ? code + 80 : code;
}

/* The next character. Broken bytes count as themselves. */
unsigned next_code(const char *text, size_t length, size_t *at) {
  unsigned code = 0;
  if (zx_text_utf8_next((const unsigned char *)text, length, at, &code) != ZX_TEXT_OK) {
    code = (unsigned char)text[(*at)++];
  }
  return code;
}

unsigned fold_code(unsigned code) {
  if (code < 128) {
    return code >= 'A' && code <= 'Z' ? code + 32 : code;
  }
  return zx_text_simple_lower(code);
}

int formula_compare_text(const char *left, size_t left_length, const char *right,
                         size_t right_length) {
  size_t a = 0, b = 0;
  int marks = 0;
  while (a < left_length && b < right_length) {
    unsigned x = next_code(left, left_length, &a);
    unsigned y = next_code(right, right_length, &b);
    if (x == y) {
      continue;
    }
    unsigned p = base_letter(x), q = base_letter(y);
    if (p != q) {
      return p < q ? -1 : 1;
    }
    if (!marks) {
      x = fold_code(x);
      y = fold_code(y);
      marks = x < y ? -1 : x > y;
    }
  }
  if (a < left_length || b < right_length) {
    return a < left_length ? 1 : -1;
  }
  return marks;
}

static int type_rank(const Value *value) {
  return value->kind == FORMULA_TEXT ? 1 : value->kind == FORMULA_LOGICAL ? 2 : 0;
}

int formula_compare(const Value *left, const Value *right) {
  /* An empty cell takes the type of the other side. */
  int a = type_rank(left->kind == FORMULA_EMPTY ? right : left);
  int b = type_rank(right->kind == FORMULA_EMPTY ? left : right);
  if (a != b) {
    return a < b ? -1 : 1;
  }
  if (a == 1) {
    return formula_compare_text(
        left->kind == FORMULA_EMPTY ? "" : left->as.text, left->length,
        right->kind == FORMULA_EMPTY ? "" : right->as.text, right->length);
  }
  double x = left->kind == FORMULA_EMPTY     ? 0
             : left->kind == FORMULA_LOGICAL ? left->as.logical
                                             : left->as.number;
  double y = right->kind == FORMULA_EMPTY     ? 0
             : right->kind == FORMULA_LOGICAL ? right->as.logical
                                              : right->as.number;
  return x < y ? -1 : x > y;
}
