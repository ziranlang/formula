#include "internal.h"

#include "../math/decimal.h"

/* Reads formula text into a tree. The syntax follows OpenFormula (ODF 1.3 part 4,
 * chapter 5) with A1 references as people type them: Sheet!A1:B2, a comma or
 * semicolon between arguments and {1,2;3,4} for arrays.
 *
 * Two rules follow what spreadsheet programs do with typed formulas: a sign binds
 * tighter than a power, so -2^2 is 4, and powers group from the right, so 2^3^2 is
 * 512. */

typedef struct {
  const char *text;
  uint32_t length, at;
  int depth;
  bool failed, changing, incomplete;
  FormulaToken *tokens;
  int32_t token_count, token_room;
  FormulaReference *references;
  int32_t reference_count, reference_room;
  FormulaNode *nodes;
  int32_t node_count, node_room;
  /* Never longer than the text. */
  char *strings;
  uint32_t string_count;
} Parser;

static bool is_digit(int code) {
  return code >= '0' && code <= '9';
}

static bool is_letter(int code) {
  return (code >= 'a' && code <= 'z') || (code >= 'A' && code <= 'Z');
}

static bool starts_name(int code) {
  return is_letter(code) || code == '_' || code == '\\' || code > 127;
}

static bool continues_name(int code) {
  return starts_name(code) || is_digit(code) || code == '.';
}

static int peek(const Parser *parser, uint32_t offset) {
  uint32_t at = parser->at + offset;
  return at < parser->length ? (unsigned char)parser->text[at] : -1;
}

static int32_t fail(Parser *parser) {
  parser->failed = true;
  return -1;
}

/* Makes room for one more item, doubling as needed. */
static bool grow(Parser *parser, void **items, int32_t count, int32_t *room,
                 size_t size) {
  if (count < *room) {
    return true;
  }
  int32_t next = *room ? *room * 2 : 16;
  void *larger = realloc(*items, (size_t)next * size);
  if (!larger) {
    parser->failed = true;
    return false;
  }
  *items = larger;
  *room = next;
  return true;
}

static int32_t add_token(Parser *parser, int kind, int mark, uint32_t start,
                         int32_t reference) {
  void *items = parser->tokens;
  if (!grow(parser, &items, parser->token_count, &parser->token_room,
            sizeof *parser->tokens)) {
    return -1;
  }
  parser->tokens = items;
  parser->tokens[parser->token_count] =
      (FormulaToken){(uint8_t)kind, (uint8_t)mark, start, parser->at, reference};
  return parser->token_count++;
}

static int32_t add_node(Parser *parser, int kind) {
  void *items = parser->nodes;
  if (!grow(parser, &items, parser->node_count, &parser->node_room,
            sizeof *parser->nodes)) {
    return -1;
  }
  parser->nodes = items;
  FormulaNode *node = &parser->nodes[parser->node_count];
  memset(node, 0, sizeof *node);
  node->kind = (uint8_t)kind;
  node->next = node->first = node->sheet = -1;
  return parser->node_count++;
}

static int32_t add_reference(Parser *parser, const FormulaReference *reference) {
  void *items = parser->references;
  if (!grow(parser, &items, parser->reference_count, &parser->reference_room,
            sizeof *parser->references)) {
    return -1;
  }
  parser->references = items;
  parser->references[parser->reference_count] = *reference;
  return parser->reference_count++;
}

static void skip_space(Parser *parser) {
  for (;;) {
    int code = peek(parser, 0);
    if (code == ' ' || (code >= '\t' && code <= '\r')) {
      parser->at++;
    } else if (code == 0xc2 && peek(parser, 1) == 0xa0) {
      parser->at += 2;
    } else {
      return;
    }
  }
}

/* Reads a quoted run into the strings and turns doubled quotes into one. */
static bool quoted(Parser *parser, char quote, uint32_t *start, uint32_t *length) {
  uint32_t at = parser->at + 1;
  *start = parser->string_count;
  for (; at < parser->length; at++) {
    char letter = parser->text[at];
    if (letter == quote) {
      if (at + 1 == parser->length || parser->text[at + 1] != quote) {
        parser->at = at + 1;
        *length = parser->string_count - *start;
        return true;
      }
      at++;
    }
    parser->strings[parser->string_count++] = letter;
  }
  return false;
}

static void keep_text(Parser *parser, uint32_t from, uint32_t *start,
                      uint32_t *length) {
  *start = parser->string_count;
  *length = parser->at - from;
  memcpy(parser->strings + *start, parser->text + from, *length);
  parser->string_count += *length;
}

/* -------------------------------------------------------------------- operands */

static bool sheet_word(Parser *parser, uint32_t *start, uint32_t *length) {
  if (peek(parser, 0) == '\'') {
    return quoted(parser, '\'', start, length) && *length > 0;
  }
  uint32_t from = parser->at;
  while (continues_name(peek(parser, 0))) {
    parser->at++;
  }
  keep_text(parser, from, start, length);
  return *length > 0;
}

/* Sheet names before "!": one, or two for a span of sheets. */
static bool sheet_prefix(Parser *parser, FormulaReference *reference) {
  uint32_t start = parser->at, strings = parser->string_count;
  if (peek(parser, 0) == '$') {
    parser->at++;
  }
  bool found = sheet_word(parser, &reference->sheet, &reference->sheet_length);
  if (found && peek(parser, 0) == ':') {
    parser->at++;
    found = sheet_word(parser, &reference->last_sheet, &reference->last_sheet_length);
  } else {
    reference->last_sheet = reference->sheet;
    reference->last_sheet_length = reference->sheet_length;
  }
  if (found && peek(parser, 0) == '!') {
    parser->at++;
    return true;
  }
  parser->at = start;
  parser->string_count = strings;
  reference->sheet_length = reference->last_sheet_length = 0;
  return false;
}

typedef struct {
  int32_t row, column;
  bool fixed_row, fixed_column;
} Corner;

/* One corner such as $B$7. A missing row or column gives -1. */
static bool corner(Parser *parser, Corner *result) {
  uint32_t start = parser->at;
  bool fixed_first = peek(parser, 0) == '$';
  parser->at += fixed_first;
  int32_t column = 0, row = 0;
  int letters = 0, digits = 0;
  for (; is_letter(peek(parser, 0)) && letters < 4; letters++) {
    column = column * 26 + (peek(parser, 0) & 31);
    parser->at++;
  }
  bool fixed_row = letters == 0 && fixed_first;
  if (letters && peek(parser, 0) == '$') {
    fixed_row = true;
    parser->at++;
  }
  for (; is_digit(peek(parser, 0)) && digits < 9; digits++) {
    row = row * 10 + peek(parser, 0) - '0';
    parser->at++;
  }
  int next = peek(parser, 0);
  if ((!letters && !digits) || letters > 3 || (fixed_row && !digits) ||
      column > FORMULA_COLUMNS || row > FORMULA_ROWS || (digits && row == 0) ||
      continues_name(next) || next == '(') {
    parser->at = start;
    return false;
  }
  *result = (Corner){digits ? row - 1 : -1, letters ? column - 1 : -1, fixed_row,
                     letters && fixed_first};
  return true;
}

static int32_t named(Parser *parser, int32_t sheet, uint32_t start);
static int32_t expression(Parser *parser, int limit, bool commas);

static int32_t error_value(Parser *parser, uint32_t start) {
  uint32_t length = parser->length - parser->at;
  for (length = length > 14 ? 14 : length; length > 3; length--) {
    int error = formula_error_from(parser->text + parser->at, length);
    if (error) {
      parser->at += length;
      add_token(parser, FORMULA_TOKEN_ERROR, 0, start, -1);
      int32_t node = add_node(parser, NODE_ERROR);
      if (node >= 0) {
        parser->nodes[node].error = (uint8_t)error;
      }
      return node;
    }
  }
  return fail(parser);
}

/* A cell or range with an optional sheet. -2 when the text is something else. */
static int32_t cell_reference(Parser *parser) {
  FormulaReference reference;
  uint32_t start = parser->at;
  memset(&reference, 0, sizeof reference);
  bool sheet = sheet_prefix(parser, &reference);
  if (sheet && peek(parser, 0) == '#') {
    return error_value(parser, start);
  }
  Corner first, last;
  if (!corner(parser, &first)) {
    if (!sheet) {
      return -2;
    }
    int32_t index = add_reference(parser, &reference);
    return index < 0 ? -1 : named(parser, index, start);
  }
  last = first;
  bool range = false;
  uint32_t mark = parser->at;
  skip_space(parser);
  if (peek(parser, 0) == ':') {
    parser->at++;
    skip_space(parser);
    range = corner(parser, &last) && (last.row < 0) == (first.row < 0) &&
            (last.column < 0) == (first.column < 0);
  }
  if (!range) {
    last = first;
    parser->at = mark;
    if (first.row < 0 || first.column < 0) {
      parser->at = start;
      return -2;
    }
  }
  reference.flags = (first.fixed_row ? FORMULA_FIXED_ROW : 0) |
                    (first.fixed_column ? FORMULA_FIXED_COLUMN : 0) |
                    (last.fixed_row ? FORMULA_FIXED_LAST_ROW : 0) |
                    (last.fixed_column ? FORMULA_FIXED_LAST_COLUMN : 0) |
                    (range ? 0 : FORMULA_ONE_CELL) |
                    (first.column < 0 ? FORMULA_WHOLE_ROWS : 0) |
                    (first.row < 0 ? FORMULA_WHOLE_COLUMNS : 0);
  reference.row = first.row < 0 ? 0 : first.row;
  reference.column = first.column < 0 ? 0 : first.column;
  reference.last_row = last.row < 0 ? FORMULA_ROWS - 1 : last.row;
  reference.last_column = last.column < 0 ? FORMULA_COLUMNS - 1 : last.column;
  int32_t index = add_reference(parser, &reference);
  if (index < 0) {
    return -1;
  }
  add_token(parser, FORMULA_TOKEN_REFERENCE, 0, start, index);
  int32_t node = add_node(parser, NODE_REFERENCE);
  if (node >= 0) {
    parser->nodes[node].as.reference = index;
  }
  return node;
}

static bool read_number(Parser *parser, double *value) {
  uint32_t start = parser->at;
  char digits[400];
  size_t count = 0;
  int64_t exponent = 0;
  bool point = false, any = false;
  for (;; parser->at++) {
    int code = peek(parser, 0);
    if (code == '.' && !point) {
      point = true;
      continue;
    }
    if (!is_digit(code)) {
      break;
    }
    any = true;
    if (count < sizeof digits) {
      digits[count++] = (char)code;
      exponent -= point;
    } else {
      exponent += !point;
    }
  }
  if (!any) {
    parser->at = start;
    return false;
  }
  if ((peek(parser, 0) | 32) == 'e') {
    uint32_t sign = peek(parser, 1) == '+' || peek(parser, 1) == '-';
    if (is_digit(peek(parser, 1 + sign))) {
      bool down = peek(parser, 1) == '-';
      int written = 0;
      parser->at += 1 + sign;
      for (; is_digit(peek(parser, 0)); parser->at++) {
        written = written < 100000 ? written * 10 + peek(parser, 0) - '0' : written;
      }
      exponent += down ? -written : written;
    }
  }
  *value = ziran_decimal(digits, count, exponent);
  return true;
}

static int32_t constant(Parser *parser) {
  skip_space(parser);
  uint32_t start = parser->at;
  int code = peek(parser, 0);
  if (code == '#') {
    return error_value(parser, start);
  }
  int32_t node = -1;
  if (code == '"') {
    uint32_t text, length;
    if (!quoted(parser, '"', &text, &length)) {
      return fail(parser);
    }
    add_token(parser, FORMULA_TOKEN_TEXT, 0, start, -1);
    node = add_node(parser, NODE_TEXT);
    if (node >= 0) {
      parser->nodes[node].as.text.start = text;
      parser->nodes[node].as.text.length = length;
    }
    return node;
  }
  if (is_letter(code)) {
    while (is_letter(peek(parser, 0))) {
      parser->at++;
    }
    Value word = value_text(parser->text + start, parser->at - start);
    word = formula_to_logical(word);
    if (is_error(word)) {
      return fail(parser);
    }
    add_token(parser, FORMULA_TOKEN_WORD, 0, start, -1);
    node = add_node(parser, NODE_LOGICAL);
    if (node >= 0) {
      parser->nodes[node].logical = word.as.logical;
    }
    return node;
  }
  double sign = 1, number;
  if (code == '-' || code == '+') {
    sign = code == '-' ? -1 : 1;
    parser->at++;
  }
  if (!read_number(parser, &number)) {
    return fail(parser);
  }
  add_token(parser, FORMULA_TOKEN_NUMBER, 0, start, -1);
  node = add_node(parser, NODE_NUMBER);
  if (node >= 0) {
    parser->nodes[node].as.number = sign * number;
  }
  return node;
}

/* Adds CHILD at the end of the list that ends in *LAST. */
static void append(Parser *parser, int32_t parent, int32_t *last, int32_t child) {
  if (child < 0) {
    return;
  }
  if (*last < 0) {
    parser->nodes[parent].first = child;
  } else {
    parser->nodes[*last].next = child;
  }
  parser->nodes[parent].count++;
  *last = child;
}

static int32_t array(Parser *parser) {
  uint32_t start = parser->at++;
  add_token(parser, FORMULA_TOKEN_BRACE_OPEN, 0, start, -1);
  int32_t node = add_node(parser, NODE_ARRAY), last = -1;
  int32_t rows = 1, columns = -1, column = 0;
  while (!parser->failed) {
    append(parser, node, &last, constant(parser));
    column++;
    skip_space(parser);
    start = parser->at;
    int code = peek(parser, 0);
    if (code == ',') {
      parser->at++;
      add_token(parser, FORMULA_TOKEN_COLUMN, 0, start, -1);
      continue;
    }
    if (code != ';' && code != '}') {
      return fail(parser);
    }
    if (columns >= 0 && column != columns) {
      return fail(parser);
    }
    columns = column;
    column = 0;
    parser->at++;
    if (code == '}') {
      add_token(parser, FORMULA_TOKEN_BRACE_CLOSE, 0, start, -1);
      break;
    }
    add_token(parser, FORMULA_TOKEN_ROW, 0, start, -1);
    rows++;
  }
  if (!parser->failed) {
    parser->nodes[node].as.rows = rows;
  }
  return node;
}

static void call_items(Parser *parser, int32_t node) {
  int32_t last = -1;
  skip_space(parser);
  uint32_t start = parser->at;
  if (peek(parser, 0) == ')') {
    parser->at++;
    add_token(parser, FORMULA_TOKEN_CLOSE, 0, start, -1);
    return;
  }
  while (!parser->failed) {
    skip_space(parser);
    int code = peek(parser, 0);
    bool missing = code == ',' || code == ';' || code == ')';
    append(parser, node, &last,
           missing ? add_node(parser, NODE_MISSING) : expression(parser, 1, true));
    skip_space(parser);
    start = parser->at;
    code = peek(parser, 0);
    if (code != ',' && code != ';' && code != ')') {
      fail(parser);
      return;
    }
    parser->at++;
    add_token(parser, code == ')' ? FORMULA_TOKEN_CLOSE : FORMULA_TOKEN_ARGUMENT, 0,
              start, -1);
    if (code == ')') {
      return;
    }
  }
}

static int32_t named(Parser *parser, int32_t sheet, uint32_t start) {
  uint32_t from = parser->at;
  if (!starts_name(peek(parser, 0))) {
    return fail(parser);
  }
  while (continues_name(peek(parser, 0))) {
    parser->at++;
  }
  uint32_t length = parser->at - from;
  const char *name = parser->text + from;
  if (peek(parser, 0) == '(') {
    if (sheet >= 0) {
      return fail(parser);
    }
    add_token(parser, FORMULA_TOKEN_FUNCTION, 0, start, -1);
    uint32_t open = parser->at++;
    add_token(parser, FORMULA_TOKEN_OPEN, 0, open, -1);
    int32_t node = add_node(parser, NODE_CALL);
    if (node < 0) {
      return -1;
    }
    const FormulaFunction *function = formula_function(name, length);
    parser->nodes[node].function = function;
    parser->nodes[node].as.text.start = parser->string_count;
    parser->nodes[node].as.text.length = length;
    memcpy(parser->strings + parser->string_count, name, length);
    parser->string_count += length;
    parser->changing = parser->changing || (function && function->changing);
    parser->incomplete = parser->incomplete || !function || !function->run;
    call_items(parser, node);
    return node;
  }
  Value logical = formula_to_logical(value_text(name, length));
  if (sheet < 0 && logical.kind == FORMULA_LOGICAL) {
    add_token(parser, FORMULA_TOKEN_WORD, 0, start, -1);
    int32_t node = add_node(parser, NODE_LOGICAL);
    if (node >= 0) {
      parser->nodes[node].logical = logical.as.logical;
    }
    return node;
  }
  add_token(parser, FORMULA_TOKEN_NAME, 0, start, sheet);
  int32_t node = add_node(parser, NODE_NAME);
  if (node >= 0) {
    keep_text(parser, from, &parser->nodes[node].as.text.start,
              &parser->nodes[node].as.text.length);
    parser->nodes[node].sheet = sheet;
  }
  return node;
}

static int32_t primary(Parser *parser) {
  skip_space(parser);
  uint32_t start = parser->at;
  int code = peek(parser, 0);
  if (code == '(') {
    parser->at++;
    add_token(parser, FORMULA_TOKEN_OPEN, 0, start, -1);
    int32_t node = expression(parser, 1, false);
    skip_space(parser);
    start = parser->at;
    if (parser->failed || peek(parser, 0) != ')') {
      return fail(parser);
    }
    parser->at++;
    add_token(parser, FORMULA_TOKEN_CLOSE, 0, start, -1);
    return node;
  }
  if (code == '{') {
    return array(parser);
  }
  if (code == '"' || code == '#') {
    return constant(parser);
  }
  int32_t node = cell_reference(parser);
  if (node != -2) {
    return node;
  }
  return is_digit(code) || code == '.' ? constant(parser) : named(parser, -1, start);
}

/* ------------------------------------------------------------------- operators */

/* Higher binds tighter. Reference operators bind before signs and percent. */
enum { COMPARE = 1, JOIN, SUM, PRODUCT, POWER, SIGN, UNION, COMMON, RANGE };

/* The operator at this place, or zero. SIZE gets its length. */
static int operator_at(Parser *parser, bool commas, int *rank, uint32_t *size) {
  uint32_t before = parser->at;
  skip_space(parser);
  bool spaced = parser->at > before;
  int code = peek(parser, 0), next = peek(parser, 1);
  *size = 1;
  switch (code) {
  case '<':
    *rank = COMPARE;
    if (next == '=' || next == '>') {
      *size = 2;
      return next == '=' ? 'l' : 'n';
    }
    return code;
  case '>':
    *rank = COMPARE;
    if (next == '=') {
      *size = 2;
      return 'g';
    }
    return code;
  case '=':
    *rank = COMPARE;
    return code;
  case '&':
    *rank = JOIN;
    return code;
  case '+':
  case '-':
    *rank = SUM;
    return code;
  case '*':
  case '/':
    *rank = PRODUCT;
    return code;
  case '^':
    *rank = POWER;
    return code;
  case '~':
    *rank = UNION;
    return code;
  case ',':
    *rank = UNION;
    return commas ? 0 : '~';
  case '!':
    *rank = COMMON;
    return ' ';
  case ':':
    *rank = RANGE;
    return code;
  default:
    if (spaced && (starts_name(code) || code == '$' || code == '\'' || code == '(')) {
      *rank = COMMON;
      *size = 0;
      return ' ';
    }
    return 0;
  }
}

static bool gives_reference(const Parser *parser, int32_t node) {
  if (node < 0) {
    return false;
  }
  const FormulaNode *item = &parser->nodes[node];
  return item->kind == NODE_REFERENCE || item->kind == NODE_NAME ||
         item->kind == NODE_CALL || item->kind == NODE_ERROR ||
         (item->kind == NODE_BINARY &&
          (item->mark == ':' || item->mark == ' ' || item->mark == '~'));
}

/* An operand with its signs before and percent marks behind. */
static int32_t operand(Parser *parser, int limit, bool commas) {
  skip_space(parser);
  uint32_t start = parser->at;
  int code = peek(parser, 0);
  if ((code != '-' && code != '+') || limit > SIGN) {
    return primary(parser);
  }
  parser->at++;
  add_token(parser, FORMULA_TOKEN_OPERATOR, code, start, -1);
  int32_t child = expression(parser, SIGN, commas);
  int32_t node = add_node(parser, NODE_SIGN), last = -1;
  if (node >= 0) {
    parser->nodes[node].mark = (uint8_t)code;
    append(parser, node, &last, child);
  }
  return node;
}

/* Precedence climbing: reads operators that bind at least as tightly as LIMIT. */
static int32_t expression(Parser *parser, int limit, bool commas) {
  if (parser->failed || ++parser->depth > FORMULA_DEPTH_LIMIT) {
    return fail(parser);
  }
  int32_t left = operand(parser, limit, commas);
  int percents = 0;
  while (!parser->failed) {
    uint32_t before = parser->at;
    skip_space(parser);
    if (peek(parser, 0) == '%' && limit <= SIGN) {
      uint32_t start = parser->at++;
      if (++percents > FORMULA_DEPTH_LIMIT) {
        return fail(parser);
      }
      add_token(parser, FORMULA_TOKEN_OPERATOR, '%', start, -1);
      int32_t node = add_node(parser, NODE_PERCENT), last = -1;
      if (node >= 0) {
        append(parser, node, &last, left);
      }
      left = node;
      continue;
    }
    parser->at = before;
    int rank = 0;
    uint32_t size;
    int mark = operator_at(parser, commas, &rank, &size);
    bool references = mark == ':' || mark == ' ' || mark == '~';
    if (!mark || rank < limit || (references && !gives_reference(parser, left))) {
      parser->at = before;
      break;
    }
    uint32_t start = parser->at;
    parser->at += size;
    if (size) {
      add_token(parser, FORMULA_TOKEN_OPERATOR, mark, start, -1);
    }
    /* A power groups from the right, everything else from the left. */
    int32_t right = expression(parser, mark == '^' ? rank : rank + 1, commas);
    if (references && !gives_reference(parser, right)) {
      return fail(parser);
    }
    int32_t node = add_node(parser, NODE_BINARY), last = -1;
    if (node >= 0) {
      parser->nodes[node].mark = (uint8_t)mark;
      append(parser, node, &last, left);
      append(parser, node, &last, right);
    }
    left = node;
  }
  parser->depth--;
  return left;
}

/* ------------------------------------------------------------------------ tree */

static size_t aligned(size_t size) {
  return (size + 7) / 8 * 8;
}

/* One block holds the tree and everything it points to. */
static FormulaTree *finish(const Parser *parser, int32_t root) {
  size_t header = aligned(sizeof(FormulaTree));
  size_t nodes = aligned((size_t)parser->node_count * sizeof *parser->nodes);
  size_t references =
      aligned((size_t)parser->reference_count * sizeof *parser->references);
  size_t tokens = aligned((size_t)parser->token_count * sizeof *parser->tokens);
  size_t total =
      header + nodes + references + tokens + parser->length + 1 + parser->string_count;
  char *block = malloc(total);
  if (!block) {
    return NULL;
  }
  FormulaTree *tree = (FormulaTree *)block;
  char *at = block + header;
  tree->nodes =
      memcpy(at, parser->nodes, (size_t)parser->node_count * sizeof *parser->nodes);
  at += nodes;
  tree->references = (const FormulaReference *)at;
  if (parser->reference_count) {
    memcpy(at, parser->references,
           (size_t)parser->reference_count * sizeof *parser->references);
  }
  at += references;
  tree->tokens =
      memcpy(at, parser->tokens, (size_t)parser->token_count * sizeof *parser->tokens);
  at += tokens;
  memcpy(at, parser->text, parser->length);
  at[parser->length] = 0;
  tree->text = at;
  at += parser->length + 1;
  memcpy(at, parser->strings, parser->string_count);
  tree->strings = at;
  tree->length = parser->length;
  tree->token_count = parser->token_count;
  tree->reference_count = parser->reference_count;
  tree->node_count = parser->node_count;
  tree->root = root;
  tree->changing = parser->changing;
  tree->incomplete = parser->incomplete;
  return tree;
}

FormulaTree *formula_parse(const char *text, size_t length) {
  if (length < 2 || length > FORMULA_TEXT_LIMIT || text[0] != '=') {
    return NULL;
  }
  Parser parser;
  memset(&parser, 0, sizeof parser);
  parser.text = text;
  parser.length = (uint32_t)length;
  parser.at = 1;
  /* A name before "!" can be tried twice before it proves to be one. */
  parser.strings = malloc(length * 2 + 2);
  FormulaTree *tree = NULL;
  if (parser.strings) {
    int32_t root = expression(&parser, 1, true);
    skip_space(&parser);
    if (!parser.failed && root >= 0 && parser.at == parser.length) {
      tree = finish(&parser, root);
    }
  }
  free(parser.strings);
  free(parser.tokens);
  free(parser.references);
  free(parser.nodes);
  return tree;
}

FormulaTree *formula_keep(const char *text, size_t length) {
  if (length < 1 || length > FORMULA_TEXT_LIMIT || text[0] != '=') {
    return NULL;
  }
  FormulaNode node;
  FormulaToken token;
  char none = 0;
  Parser parser;
  memset(&node, 0, sizeof node);
  memset(&token, 0, sizeof token);
  memset(&parser, 0, sizeof parser);
  node.kind = NODE_ERROR;
  node.error = FORMULA_ERROR_UNSUPPORTED;
  node.first = node.next = -1;
  parser.text = text;
  parser.length = (uint32_t)length;
  parser.strings = &none;
  parser.tokens = &token;
  parser.nodes = &node;
  parser.node_count = 1;
  parser.incomplete = true;
  return finish(&parser, 0);
}

bool formula_kept(const FormulaTree *tree) {
  return !tree->token_count;
}

bool formula_calls(const FormulaTree *tree, const char *name) {
  for (int32_t at = 0; at < tree->node_count; at++) {
    const FormulaNode *node = &tree->nodes[at];
    if (node->kind == NODE_CALL && node->function &&
        !strcmp(node->function->name, name)) {
      return true;
    }
  }
  return false;
}

bool formula_names_known(const FormulaTree *tree,
                         bool (*find)(void *state, const char *name, size_t length),
                         void *state) {
  for (int32_t at = 0; at < tree->node_count; at++) {
    const FormulaNode *node = &tree->nodes[at];
    if (node->kind == NODE_CALL ? !node->function
                                : node->kind == NODE_NAME &&
                                      !find(state, tree->strings + node->as.text.start,
                                            node->as.text.length)) {
      return false;
    }
  }
  return true;
}

void formula_tree_free(FormulaTree *tree) {
  free(tree);
}
