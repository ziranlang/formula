#include "functions.h"

/* The conditions of COUNTIF, SUMIF and the database functions. */

/* Goes through text and pattern with one place to return to, the last "*". */
static bool match_here(const char *text, size_t length, const char *pattern,
                       size_t pattern_length, size_t from, bool whole) {
  size_t at = from, in = 0;
  size_t star = 0, star_at = 0;
  bool starred = false;
  for (;;) {
    if (in == pattern_length) {
      if (!whole || at == length) {
        return true;
      }
    } else if (pattern[in] == '*') {
      starred = true;
      star = ++in;
      star_at = at;
      continue;
    } else if (at < length) {
      size_t next = at, next_in = in;
      unsigned code = next_code(text, length, &next);
      bool any = pattern[in] == '?';
      /* Microsoft Support, Using wildcard characters in searches.
       * Before ordinary characters the tilde itself must match. */
      if (pattern[in] == '~' && in + 1 < pattern_length &&
          (pattern[in + 1] == '*' || pattern[in + 1] == '?' || pattern[in + 1] == '~')) {
        next_in++;
      }
      unsigned wanted = next_code(pattern, pattern_length, &next_in);
      if (any || fold_code(code) == fold_code(wanted)) {
        at = next;
        in = next_in;
        continue;
      }
    }
    if (!starred || star_at >= length) {
      return false;
    }
    /* Let the last "*" take one more character. */
    next_code(text, length, &star_at);
    at = star_at;
    in = star;
  }
}

int64_t find_pattern(const char *text, size_t length, const char *pattern,
                     size_t pattern_length, size_t from, bool whole) {
  if (whole) {
    return match_here(text, length, pattern, pattern_length, from, true) ? (int64_t)from
                                                                         : -1;
  }
  for (size_t at = from;;) {
    if (match_here(text, length, pattern, pattern_length, at, false)) {
      return (int64_t)at;
    }
    if (at >= length) {
      return -1;
    }
    next_code(text, length, &at);
  }
}

bool has_wildcards(const Value *value) {
  return value->kind == FORMULA_TEXT && value->length &&
         (memchr(value->as.text, '*', value->length) ||
          memchr(value->as.text, '?', value->length) ||
          memchr(value->as.text, '~', value->length));
}

Condition read_condition(Context *context, Value value) {
  Condition condition = {'=', value, false, false};
  if (value.kind != FORMULA_TEXT) {
    if (value.kind == FORMULA_EMPTY || value.kind == FORMULA_MISSING) {
      /* An empty cell as the condition asks for zero. */
      condition.value = value_number(0);
    }
    return condition;
  }
  const char *text = value.as.text;
  size_t length = value.length, skip = 0;
  if (length && (text[0] == '<' || text[0] == '>' || text[0] == '=')) {
    char second = length > 1 ? text[1] : 0;
    bool pair = text[0] != '=' && (second == '=' || (text[0] == '<' && second == '>'));
    condition.mark = !pair ? text[0] : second == '>' ? 'n' : text[0] == '<' ? 'l' : 'g';
    skip = pair ? 2 : 1;
  }
  Value rest = value_text(text + skip, length - skip);
  condition.value = rest;
  if (rest.length == 0) {
    condition.empty = true;
    /* "" also finds empty text, "=" only cells without content. */
    condition.pattern = skip == 0;
    return condition;
  }
  FormulaTyped typed;
  if (formula_read_number(rest.as.text, rest.length, formula_calendar(context),
                          &typed)) {
    condition.value = value_number(typed.value);
    return condition;
  }
  Value logical = formula_to_logical(rest);
  int error = formula_error_from(rest.as.text, rest.length);
  if (!is_error(logical)) {
    condition.value = logical;
  } else if (error) {
    condition.value = value_error(error);
  } else {
    condition.pattern =
        (condition.mark == '=' || condition.mark == 'n') && has_wildcards(&rest);
  }
  return condition;
}

static bool equals(const Condition *condition, const Value *value) {
  if (condition->empty) {
    return value->kind == FORMULA_EMPTY ||
           (condition->pattern && value->kind == FORMULA_TEXT && value->length == 0);
  }
  if (condition->value.kind == FORMULA_ERROR || value->kind == FORMULA_ERROR) {
    return condition->value.kind == value->kind &&
           condition->value.error == value->error;
  }
  if (value->kind == FORMULA_EMPTY) {
    return false;
  }
  if (condition->pattern) {
    return value->kind == FORMULA_TEXT &&
           find_pattern(value->as.text, value->length, condition->value.as.text,
                        condition->value.length, 0, true) == 0;
  }
  /* Text that reads as the number counts too, as numbers in text cells do. */
  if (condition->value.kind == FORMULA_NUMBER && value->kind == FORMULA_TEXT) {
    FormulaTyped typed;
    FormulaCalendar calendar = {1970, false};
    return formula_read_number(value->as.text, value->length, calendar, &typed) &&
           typed.value == condition->value.as.number;
  }
  return value->kind == condition->value.kind &&
         formula_compare(value, &condition->value) == 0;
}

bool meets(const Condition *condition, const Value *value) {
  if (condition->mark == '=') {
    return equals(condition, value);
  }
  if (condition->mark == 'n') {
    return condition->empty ? value->kind != FORMULA_EMPTY : !equals(condition, value);
  }
  if (condition->empty || value->kind != condition->value.kind ||
      value->kind == FORMULA_ERROR) {
    return false;
  }
  int order = formula_compare(value, &condition->value);
  return condition->mark == '<'   ? order < 0
         : condition->mark == 'l' ? order <= 0
         : condition->mark == '>' ? order > 0
                                  : order >= 0;
}
