#include "internal.h"

#include "dates.h"
#include "decimal_digits.h"

/* Shows values with number format codes as ECMA-376 part 1, 18.8.30 and 18.8.31,
 * describes them. A code has up to four sections for positive, negative, zero and
 * text values, or conditions such as [>100]. */

typedef enum {
  LITERAL,
  /* One of 0, # and ?. */
  DIGIT,
  POINT,
  EXPONENT,
  SLASH,
  TEXT_VALUE,
  GENERAL,
  PERCENT,
  /* y, m, d, h, n for minutes, s, b, and a for the half of the day. */
  DATE_PART,
  ELAPSED,
  SECOND_PARTS
} TokenKind;

typedef struct {
  uint8_t kind;
  char mark;
  /* Repeated letters, or bytes of a literal at START. */
  int count, start;
  /* The fixed denominator after a slash, or zero. */
  int below;
} Token;

typedef struct {
  const char *code;
  Token *tokens;
  int count;
  int condition;
  double limit;
  uint32_t color;
  int percents, thousands, whole_digits, parts, second_digits;
  bool grouped, date, half, exponent, text, digits;
  int point, slash, power;
} Section;

typedef struct {
  const char *code;
  int length;
  Section sections[4];
  int count;
} Format;

static char lower(char letter) {
  return letter >= 'A' && letter <= 'Z' ? (char)(letter + 32) : letter;
}

static bool same_word(const char *text, int length, const char *word) {
  int at = 0;
  while (at < length && word[at] && lower(text[at]) == word[at]) {
    at++;
  }
  return at == length && !word[at];
}

/* Where the character at AT ends together with what it protects. */
static int step_over(const char *code, int length, int at) {
  char mark = code[at];
  if (mark == '"' || mark == '[') {
    int end = at + 1;
    while (end < length && code[end] != (mark == '"' ? '"' : ']')) {
      end++;
    }
    return end < length ? end + 1 : length;
  }
  int next = at + (mark == '\\' || mark == '_' || mark == '*' ? 2 : 1);
  return next < length ? next : length;
}

/* Bytes of the UTF-8 character at AT. */
static int character_size(const char *code, int length, int at) {
  int end = at + 1;
  while (end < length && ((unsigned char)code[end] & 0xc0) == 0x80) {
    end++;
  }
  return end - at;
}

static Token *add(Section *section, int kind, char mark, int start, int count) {
  Token *token = &section->tokens[section->count++];
  *token = (Token){(uint8_t)kind, mark, count, start, 0};
  return token;
}

static const struct {
  const char *name;
  uint32_t color;
} colors[] = {{"black", 0x000000ffu},   {"blue", 0x0000ffffu},  {"cyan", 0x00ffffffu},
              {"green", 0x00ff00ffu},   {"red", 0xff0000ffu},   {"white", 0xffffffffu},
              {"magenta", 0xff00ffffu}, {"yellow", 0xffff00ffu}};

/* What stands in square brackets from START to END. */
static void read_bracket(Section *section, int start, int end) {
  const char *inner = section->code + start;
  int length = end - start;
  if (length < 1) {
    return;
  }
  for (size_t i = 0; i < sizeof colors / sizeof *colors; i++) {
    if (same_word(inner, length, colors[i].name)) {
      section->color = colors[i].color;
      return;
    }
  }
  if (inner[0] == '$') {
    /* [$symbol-locale] shows only the symbol. */
    int stop = length;
    for (int i = 1; i < length; i++) {
      stop = inner[i] == '-' ? i : stop;
    }
    if (stop > 1) {
      add(section, LITERAL, 0, start + 1, stop - 1);
    }
    return;
  }
  if (inner[0] == '<' || inner[0] == '>' || inner[0] == '=') {
    char second = length > 1 ? inner[1] : 0;
    bool pair =
        inner[0] != '=' && (second == '=' || (inner[0] == '<' && second == '>'));
    FormulaTyped typed;
    FormulaCalendar calendar = {1970, false};
    int skip = pair ? 2 : 1;
    if (formula_read_number(inner + skip, (size_t)(length - skip), calendar, &typed)) {
      section->condition = !pair             ? inner[0]
                           : second == '>'   ? 'n'
                           : inner[0] == '<' ? 'l'
                                             : 'g';
      section->limit = typed.value;
    }
    return;
  }
  char first = lower(inner[0]);
  if (first == 'h' || first == 'm' || first == 's') {
    for (int i = 1; i < length; i++) {
      if (lower(inner[i]) != first) {
        return;
      }
    }
    add(section, ELAPSED, first, start, length);
    section->date = true;
  }
}

/* "m" means minutes right after hours or right before seconds. */
static void mark_minutes(Section *section) {
  char before = 0;
  Token *waiting = NULL;
  for (int i = 0; i < section->count; i++) {
    Token *token = &section->tokens[i];
    if (token->kind != DATE_PART && token->kind != ELAPSED) {
      continue;
    }
    if (token->mark == 's' && waiting) {
      waiting->mark = 'n';
    }
    waiting = NULL;
    if (token->kind == DATE_PART && token->mark == 'm' && token->count < 3) {
      if (before == 'h') {
        token->mark = 'n';
      } else {
        waiting = token;
      }
    }
    if (token->mark != 'a') {
      before = token->mark;
    }
  }
}

static bool is_place(char mark) {
  return mark == '0' || mark == '#' || mark == '?';
}

static void read_section(Section *section, const char *code, int at, int end) {
  section->code = code;
  section->point = section->slash = section->power = -1;
  while (at < end) {
    char mark = code[at], small = lower(mark);
    int next = step_over(code, end, at);
    if (mark == '"') {
      int stop = next > at + 1 && code[next - 1] == '"' ? next - 1 : next;
      if (stop > at + 1) {
        add(section, LITERAL, 0, at + 1, stop - at - 1);
      }
    } else if (mark == '\\') {
      if (next > at + 1) {
        int size = character_size(code, end, at + 1);
        add(section, LITERAL, 0, at + 1, size);
        next = at + 1 + size;
      }
    } else if (mark == '_') {
      /* A gap as wide as the character that follows. */
      add(section, LITERAL, ' ', at, 0);
      next = at + 1 < end ? at + 1 + character_size(code, end, at + 1) : end;
    } else if (mark == '*') {
      /* Filling the cell is for the program that draws it. */
      next = at + 1 < end ? at + 1 + character_size(code, end, at + 1) : end;
    } else if (mark == '[') {
      read_bracket(section, at + 1, code[next - 1] == ']' ? next - 1 : next);
    } else if (small == 'g' && end - at >= 7 && same_word(code + at, 7, "general")) {
      add(section, GENERAL, 0, at, 7);
      next = at + 7;
    } else if (small == 'a' && end - at >= 5 && same_word(code + at, 5, "am/pm")) {
      add(section, DATE_PART, 'a', at, 2);
      section->date = section->half = true;
      next = at + 5;
    } else if (small == 'a' && end - at >= 3 && same_word(code + at, 3, "a/p")) {
      add(section, DATE_PART, 'a', at, 1);
      section->date = section->half = true;
      next = at + 3;
    } else if (is_place(mark)) {
      add(section, DIGIT, mark, at, 1);
      section->digits = true;
      section->whole_digits += section->point < 0 && section->power < 0;
    } else if (mark == ',' && section->digits) {
      /* Between digits a comma groups thousands, after the last it divides. */
      int more = next;
      while (more < end && code[more] == ',') {
        more++;
      }
      if (more < end && is_place(code[more])) {
        section->grouped = true;
      } else {
        section->thousands++;
      }
    } else if (mark == '.' && section->date && next < end && code[next] == '0') {
      while (next < end && code[next] == '0') {
        next++;
      }
      int count = next - at - 1 > 9 ? 9 : next - at - 1;
      add(section, SECOND_PARTS, '.', at, count);
      section->second_digits = count;
    } else if (mark == '.' && section->point < 0) {
      section->point = section->count;
      add(section, POINT, '.', at, 1);
      section->digits = true;
    } else if (small == 'e' && section->digits && !section->date && next < end &&
               (code[next] == '+' || code[next] == '-')) {
      section->power = section->count;
      section->exponent = true;
      add(section, EXPONENT, code[next], at, 1);
      next++;
    } else if (memchr("ymdhsbe", small, 7)) {
      while (next < end && lower(code[next]) == small) {
        next++;
      }
      add(section, DATE_PART, small == 'e' ? 'y' : small, at,
          small == 'e' ? 4 : next - at);
      section->date = true;
    } else if (mark == '/' && section->digits && !section->date && section->slash < 0) {
      section->slash = section->count;
      Token *token = add(section, SLASH, '/', at, 1);
      while (next < end && code[next] >= '0' && code[next] <= '9' &&
             (token->below || code[next] != '0') && token->below < 1000000) {
        token->below = token->below * 10 + code[next++] - '0';
      }
    } else if (mark == '%') {
      add(section, PERCENT, '%', at, 1);
      section->percents++;
    } else if (mark == '@') {
      add(section, TEXT_VALUE, 0, at, 1);
      section->text = true;
    } else {
      next = at + character_size(code, end, at);
      add(section, LITERAL, 0, at, next - at);
    }
    at = next;
  }
  if (section->date) {
    mark_minutes(section);
  }
}

static bool read_format(FormulaArena *arena, const char *code, size_t size,
                        Format *format) {
  memset(format, 0, sizeof *format);
  /* Longer codes are cut. Spreadsheet programs stop at 255 characters. */
  int length = size > 1024 ? 1024 : (int)size;
  format->code = code;
  format->length = length;
  Token *tokens = formula_allocate(arena, ((size_t)length + 1) * sizeof *tokens);
  if (!tokens) {
    return false;
  }
  int start = 0, at = 0;
  while (format->count < 4) {
    while (at < length && code[at] != ';') {
      at = step_over(code, length, at);
    }
    Section *section = &format->sections[format->count++];
    section->tokens = tokens;
    read_section(section, code, start, at);
    tokens += section->count;
    if (at >= length) {
      break;
    }
    start = ++at;
  }
  return true;
}

/* --------------------------------------------------------------------- numbers */

static void put(FormulaText *out, char letter) {
  formula_append(out, &letter, 1);
}

static void put_count(FormulaText *out, char letter, int count) {
  for (int i = 0; i < count; i++) {
    put(out, letter);
  }
}

/* A whole number with at least WIDTH digits. */
static void put_whole(FormulaText *out, double value, int width) {
  char text[24];
  int at = sizeof text;
  do {
    double tenth = floor(value / 10);
    text[--at] = (char)('0' + (int)(value - tenth * 10));
    value = tenth;
  } while (value > 0 && at > 0);
  put_count(out, '0', width - (int)sizeof text + at);
  formula_append(out, text + at, sizeof text - (size_t)at);
}

static void put_literal(FormulaText *out, const Section *section, const Token *token) {
  if (token->mark == ' ') {
    put(out, ' ');
  } else {
    formula_append(out, section->code + token->start, (size_t)token->count);
  }
}

/* The digit of the whole part POSITION places left of the point. */
static void put_position(FormulaText *out, const Section *section,
                         const FormulaDecimal *number, int position) {
  put(out, (char)('0' + formula_digit(number, number->point - 1 - position)));
  if (section->grouped && position > 0 && position % 3 == 0) {
    put(out, ',');
  }
}

/* One placeholder before the point. The first also shows digits that have no
 * place of their own. */
static void put_place(FormulaText *out, const Section *section,
                      const FormulaDecimal *number, char mark, int position, bool first,
                      bool *zeros) {
  int digits = number->count ? number->point : 0;
  *zeros = *zeros || mark == '0';
  if (position < digits) {
    for (int extra = digits - 1; first && extra > position; extra--) {
      put_position(out, section, number, extra);
    }
    put_position(out, section, number, position);
  } else if (*zeros) {
    put_position(out, section, number, position);
  } else if (mark == '?') {
    put(out, ' ');
  }
}

/* The last place after the point that is shown. */
static int last_place(const Section *section, const FormulaDecimal *number,
                      int places) {
  int last = -1, place = 0;
  int end = section->power < 0 ? section->count : section->power;
  for (int i = section->point + 1; i < end && place < places; i++) {
    if (section->tokens[i].kind == DIGIT) {
      if (section->tokens[i].mark == '0' ||
          formula_digit(number, number->point + place) != 0) {
        last = place;
      }
      place++;
    }
  }
  return last;
}

static int decimal_places(const Section *section) {
  int places = 0;
  int end = section->power < 0 ? section->count : section->power;
  for (int i = section->point + 1; section->point >= 0 && i < end; i++) {
    places += section->tokens[i].kind == DIGIT;
  }
  return places;
}

/* Returns whether any digit other than zero is shown. */
static bool show_number(FormulaText *out, const Section *section, double size) {
  FormulaDecimal number = formula_decimal(size);
  int places = decimal_places(section), exponent = 0;
  if (number.count) {
    number.point += 2 * section->percents - 3 * section->thousands;
    if (section->exponent) {
      /* ##0.0E+0 keeps the exponent a multiple of three. */
      int step = section->whole_digits > 1 ? section->whole_digits : 1;
      int power = number.point - 1;
      exponent = (power >= 0 ? power / step : -((step - 1 - power) / step)) * step;
      number.point -= exponent;
      formula_round_places(&number, places, FORMULA_HALF_UP);
      if (number.point > step) {
        number.point -= step;
        exponent += step;
      }
    }
    bool general = !section->digits;
    if (!general) {
      formula_round_places(&number, places, FORMULA_HALF_UP);
    }
  }
  int position = section->whole_digits, place = 0;
  int last = last_place(section, &number, places);
  bool first = true, zeros = false, power_shown = false;
  for (int i = 0; i < section->count; i++) {
    const Token *token = &section->tokens[i];
    if (token->kind == DIGIT) {
      if (section->power >= 0 && i > section->power) {
        if (!power_shown) {
          int width = 0;
          for (int j = i; j < section->count; j++) {
            width += section->tokens[j].kind == DIGIT;
          }
          put_whole(out, exponent < 0 ? -exponent : exponent, width);
        }
        power_shown = true;
      } else if (section->point >= 0 && i > section->point) {
        if (place <= last) {
          put(out, (char)('0' + formula_digit(&number, number.point + place)));
        } else if (token->mark == '?') {
          put(out, ' ');
        }
        place++;
      } else {
        put_place(out, section, &number, token->mark, --position, first, &zeros);
        first = false;
      }
    } else if (token->kind == POINT) {
      if (section->whole_digits == 0 && number.count) {
        for (int extra = number.point - 1; extra >= 0; extra--) {
          put_position(out, section, &number, extra);
        }
      }
      put(out, '.');
    } else if (token->kind == EXPONENT) {
      put(out, section->code[token->start]);
      if (exponent < 0 || token->mark == '+') {
        put(out, exponent < 0 ? '-' : '+');
      }
    } else if (token->kind == GENERAL) {
      char text[FORMULA_NUMBER_TEXT];
      int length = formula_number_text(formula_decimal_value(&number), text);
      formula_append(out, text, (size_t)length);
    } else if (token->kind == PERCENT) {
      put(out, '%');
    } else if (token->kind == LITERAL) {
      put_literal(out, section, token);
    }
  }
  return number.count > 0;
}

/* The nearest fraction with a denominator up to LIMIT, from the convergents of
 * the continued fraction and the last step shortened (A. Khinchin, Continued
 * Fractions, 1964, chapter 6). */
static void nearest_fraction(double value, double limit, double *above, double *below) {
  double h0 = 0, h1 = 1, k0 = 1, k1 = 0, rest = value;
  for (int step = 0; step < 40; step++) {
    double whole = floor(rest);
    double h2 = whole * h1 + h0, k2 = whole * k1 + k0;
    if (k2 > limit) {
      double last = floor((limit - k0) / k1);
      double h = last * h1 + h0, k = last * k1 + k0;
      bool better = fabs(h / k - value) < fabs(h1 / k1 - value);
      *above = better ? h : h1;
      *below = better ? k : k1;
      return;
    }
    h0 = h1;
    h1 = h2;
    k0 = k1;
    k1 = k2;
    if (rest - whole < 1e-11) {
      break;
    }
    rest = 1 / (rest - whole);
  }
  *above = h1;
  *below = k1;
}

static int whole_width(double value) {
  int width = 1;
  for (; value >= 10; value = floor(value / 10)) {
    width++;
  }
  return width;
}

static bool show_fraction(FormulaText *out, const Section *section, double size) {
  const Token *tokens = section->tokens;
  int top_end = section->slash;
  while (top_end > 0 && tokens[top_end - 1].kind != DIGIT) {
    top_end--;
  }
  int top = top_end;
  while (top > 0 && tokens[top - 1].kind == DIGIT) {
    top--;
  }
  int bottom = section->slash + 1, bottom_end = bottom;
  while (bottom_end < section->count && tokens[bottom_end].kind == DIGIT) {
    bottom_end++;
  }
  int fixed = tokens[section->slash].below;
  bool mixed = false;
  int whole_places = 0;
  for (int i = 0; i < top; i++) {
    mixed = mixed || tokens[i].kind == DIGIT;
    whole_places += tokens[i].kind == DIGIT;
  }
  double whole = mixed ? floor(size) : 0, above, below = fixed;
  int places = bottom_end - bottom;
  if (fixed) {
    above = floor((size - whole) * fixed + 0.5);
  } else {
    nearest_fraction(size - whole,
                     pow(10, places > 7   ? 7
                             : places < 1 ? 1
                                          : places) -
                         1,
                     &above, &below);
  }
  if (mixed && above == below) {
    whole += 1;
    above = 0;
  }
  bool blank = mixed && above == 0;
  FormulaDecimal number = formula_decimal(whole);
  bool first = true, zeros = false;
  int position = whole_places;
  for (int i = 0; i < section->count; i++) {
    const Token *token = &tokens[i];
    if (i >= top && i < top_end) {
      if (i > top) {
        continue;
      }
      int width = blank ? 0 : whole_width(above);
      put_count(out, ' ', top_end - top - width);
      if (!blank) {
        put_whole(out, above, 1);
      }
    } else if (i == section->slash) {
      put(out, blank ? ' ' : '/');
      int width = blank ? 0 : whole_width(below);
      if (!blank) {
        put_whole(out, below, 1);
      }
      put_count(out, ' ', (fixed ? whole_width(fixed) : places) - width);
    } else if (token->kind == DIGIT) {
      if (i < top) {
        /* A whole part of zero shows only when there is no fraction. */
        if (blank && !number.count && position == 1) {
          put(out, '0');
        } else {
          put_place(out, section, &number, token->mark, position - 1, first, &zeros);
        }
        position--;
        first = false;
      }
    } else if (token->kind == LITERAL) {
      put_literal(out, section, token);
    } else if (token->kind == PERCENT) {
      put(out, '%');
    }
  }
  return whole != 0 || above != 0;
}

/* ----------------------------------------------------------------------- dates */

static void put_name(FormulaText *out, const char *name, int letters) {
  size_t length = strlen(name);
  formula_append(out, name, letters == 0 ? length : (size_t)letters);
}

static bool show_date(FormulaText *out, const Section *section, double serial,
                      bool from_1904) {
  bool carry;
  FormulaTime time = formula_time(serial, section->second_digits, &carry);
  double day = floor(serial) + carry;
  int second = (int)time.second;
  FormulaDate date = {0, 0, 0};
  bool elapsed = false;
  for (int i = 0; i < section->count; i++) {
    elapsed = elapsed || section->tokens[i].kind == ELAPSED;
  }
  if (!formula_date(day, from_1904, &date) && !elapsed) {
    return false;
  }
  for (int i = 0; i < section->count; i++) {
    const Token *token = &section->tokens[i];
    int count = token->count;
    if (token->kind == LITERAL) {
      put_literal(out, section, token);
      continue;
    }
    if (token->kind == ELAPSED) {
      double total = day * 24 + time.hour;
      if (token->mark != 'h') {
        total = total * 60 + time.minute;
      }
      if (token->mark == 's') {
        total = total * 60 + second;
      }
      if (total < 0) {
        put(out, '-');
      }
      put_whole(out, fabs(total), count);
      continue;
    }
    if (token->kind == SECOND_PARTS) {
      double parts = (time.second - second) * pow(10, count);
      put(out, '.');
      put_whole(out, floor(parts + 0.5), count);
      continue;
    }
    if (token->kind == POINT) {
      put(out, '.');
      continue;
    }
    if (token->kind != DATE_PART) {
      continue;
    }
    int width = count > 1 ? 2 : 1;
    switch (token->mark) {
    case 'y':
      put_whole(out, count < 3 ? date.year % 100 : date.year, count < 3 ? 2 : 4);
      break;
    case 'b':
      /* Buddhist years. */
      put_whole(out, count < 3 ? (date.year + 543) % 100 : date.year + 543,
                count < 3 ? 2 : 4);
      break;
    case 'm':
      if (count > 2) {
        put_name(out, formula_months[date.month - 1],
                 count == 3   ? 3
                 : count == 5 ? 1
                              : 0);
      } else {
        put_whole(out, date.month, width);
      }
      break;
    case 'd':
      if (count > 2) {
        put_name(out, formula_days[(formula_weekday(&date) + 1) % 7],
                 count == 3 ? 3 : 0);
      } else {
        put_whole(out, date.day, width);
      }
      break;
    case 'h':
      put_whole(out, section->half ? (time.hour + 11) % 12 + 1 : time.hour, width);
      break;
    case 'n':
      put_whole(out, time.minute, width);
      break;
    case 's':
      put_whole(out, second, width);
      break;
    default:
      formula_append(out, time.hour < 12 ? "AM" : "PM", (size_t)count);
    }
  }
  return true;
}

/* ---------------------------------------------------------------------- values */

static bool meets(double value, int condition, double limit) {
  switch (condition) {
  case '<':
    return value < limit;
  case 'l':
    return value <= limit;
  case '>':
    return value > limit;
  case 'g':
    return value >= limit;
  case '=':
    return value == limit;
  default:
    return value != limit;
  }
}

static int choose_section(const Format *format, double value) {
  const Section *sections = format->sections;
  if (sections[0].condition || (format->count > 1 && sections[1].condition)) {
    for (int i = 0; i < format->count; i++) {
      if (sections[i].condition ? meets(value, sections[i].condition, sections[i].limit)
                                : i > 0) {
        return i;
      }
    }
    return format->count - 1;
  }
  if (value < 0 && format->count > 1) {
    return 1;
  }
  return value == 0 && format->count > 2 ? 2 : 0;
}

static void show_text(FormulaText *out, const Section *section, const Value *value) {
  for (int i = 0; i < section->count; i++) {
    const Token *token = &section->tokens[i];
    if (token->kind == TEXT_VALUE || token->kind == GENERAL) {
      formula_append(out, value->as.text, value->length);
    } else if (token->kind == LITERAL) {
      put_literal(out, section, token);
    }
  }
}

static bool show_value(FormulaText *out, const Format *format, double value,
                       bool from_1904, uint32_t *color) {
  int chosen = choose_section(format, value);
  const Section *section = &format->sections[chosen];
  if (color) {
    *color = section->color;
  }
  /* The second section shows losses without a sign of its own. */
  bool plain = format->sections[0].condition == 0 && section->condition == 0;
  double size = chosen == 1 && plain ? fabs(value) : value;
  if (section->date) {
    return show_date(out, section, size, from_1904);
  }
  if (section->text && !section->digits) {
    char text[FORMULA_NUMBER_TEXT];
    Value written = value_text(text, (size_t)formula_number_text(value, text));
    show_text(out, section, &written);
    return true;
  }
  size_t sign = out->length;
  if (size < 0) {
    put(out, '-');
  }
  bool any = section->slash >= 0 ? show_fraction(out, section, fabs(size))
                                 : show_number(out, section, fabs(size));
  if (size < 0 && !any && !out->failed) {
    /* A number that rounds to zero loses its sign. */
    memmove(out->text + sign, out->text + sign + 1, out->length - sign);
    out->length--;
  }
  return true;
}

Value formula_format(FormulaArena *arena, const Value *value, const char *code,
                     size_t length, bool from_1904, uint32_t *color) {
  if (color) {
    *color = 0;
  }
  switch (value->kind) {
  case FORMULA_ERROR: {
    const char *text = formula_error_text(value->error);
    return value_text(text, strlen(text));
  }
  case FORMULA_LOGICAL:
    return value->as.logical ? value_text("TRUE", 4) : value_text("FALSE", 5);
  case FORMULA_TEXT:
  case FORMULA_NUMBER:
    break;
  default:
    return value_text("", 0);
  }
  Format format;
  FormulaText out = {arena, NULL, 0, 0, false};
  if (!read_format(arena, code, length, &format)) {
    return value_error(FORMULA_ERROR_MEMORY);
  }
  if (value->kind == FORMULA_TEXT) {
    const Section *last = &format.sections[format.count - 1];
    if (!last->text) {
      return *value;
    }
    if (color) {
      *color = last->color;
    }
    show_text(&out, last, value);
  } else if (!show_value(&out, &format, value->as.number, from_1904, color)) {
    return value_error(FORMULA_ERROR_VALUE);
  }
  return out.failed ? value_error(FORMULA_ERROR_MEMORY)
                    : value_text(out.text ? out.text : "", out.length);
}

FormulaFormatKind formula_format_kind(const char *code, size_t length) {
  Format format;
  FormulaArena arena = {NULL, 0, false};
  FormulaFormatKind kind = FORMULA_FORMAT_NUMBER;
  if (length == 0 || (length == 7 && same_word(code, 7, "general"))) {
    return FORMULA_FORMAT_GENERAL;
  }
  if (length == 1 && code[0] == '@') {
    return FORMULA_FORMAT_TEXT;
  }
  if (read_format(&arena, code, length, &format)) {
    kind = format.sections[0].date       ? FORMULA_FORMAT_DATE
           : format.sections[0].percents ? FORMULA_FORMAT_PERCENT
                                         : FORMULA_FORMAT_NUMBER;
  }
  formula_arena_free(&arena);
  return kind;
}

/* ---------------------------------------------------------------- decimal places */

typedef struct {
  char *text;
  size_t length, capacity;
} Output;

static void copy(Output *out, const char *text, int length) {
  if (out->length + (size_t)length < out->capacity) {
    memcpy(out->text + out->length, text, (size_t)length);
  }
  out->length += (size_t)length;
}

/* Copies one section with a place more or less. False when it has none. */
static bool change_places(Output *out, const char *code, int start, int end,
                          bool more) {
  int last = -1, point = -1;
  for (int at = start; at < end; at = step_over(code, end, at)) {
    char mark = code[at];
    if (is_place(mark)) {
      last = at;
    } else if (mark == '.' && last >= 0 && point < 0) {
      point = at;
    } else if (last >= 0 && (mark == 'e' || mark == 'E' || mark == '/')) {
      break;
    }
  }
  if (last < 0 || (!more && (point < 0 || last < point))) {
    copy(out, code + start, end - start);
    return false;
  }
  if (more) {
    copy(out, code + start, last + 1 - start);
    copy(out, ".0" + (point >= 0), point < 0 ? 2 : 1);
  } else {
    copy(out, code + start, (last == point + 1 ? point : last) - start);
  }
  copy(out, code + last + 1, end - last - 1);
  return true;
}

size_t formula_format_decimals(const char *code, size_t size, bool more, char *text,
                               size_t capacity) {
  if (size > 1024 || formula_format_kind(code, size) == FORMULA_FORMAT_DATE) {
    return 0;
  }
  Output out = {text, 0, capacity};
  int length = (int)size, start = 0;
  bool changed = false;
  for (;;) {
    int end = start;
    while (end < length && code[end] != ';') {
      end = step_over(code, length, end);
    }
    changed = change_places(&out, code, start, end, more) || changed;
    if (end >= length) {
      break;
    }
    copy(&out, ";", 1);
    start = end + 1;
  }
  if (!changed || out.length >= capacity) {
    return 0;
  }
  text[out.length] = 0;
  return out.length;
}
