#include "functions.h"

/* What a value or a cell is, OpenFormula 6.13. */

static Value argument(Call *call, int index) {
  return formula_evaluate(call->context, call->nodes[index]);
}

/* A test of the value's kind, which errors do not end. */
#define TEST(name, expression)                                                         \
  static Value name(Call *call) {                                                      \
    const Value *value = &call->args[0];                                               \
    return value_logical(expression);                                                  \
  }

TEST(run_isblank, value->kind == FORMULA_EMPTY)
TEST(run_iserror, value->kind == FORMULA_ERROR)
TEST(run_iserr, value->kind == FORMULA_ERROR && value->error != FORMULA_ERROR_MISSING)
TEST(run_isna, value->kind == FORMULA_ERROR && value->error == FORMULA_ERROR_MISSING)
TEST(run_istext, value->kind == FORMULA_TEXT)
TEST(run_isnontext, value->kind != FORMULA_TEXT)
TEST(run_isnumber, value->kind == FORMULA_NUMBER)
TEST(run_islogical, value->kind == FORMULA_LOGICAL)

static Value run_iseven(Call *call) {
  return value_logical(fmod(floor(fabs(number_at(call, 0))), 2) == 0);
}

static Value run_isodd(Call *call) {
  return value_logical(fmod(floor(fabs(number_at(call, 0))), 2) == 1);
}

static Value run_isref(Call *call) {
  return value_logical(argument(call, 0).kind == FORMULA_REFERENCE);
}

/* The first cell of a reference and what the host knows about it. */
static bool describe(Call *call, const Area *area, FormulaCellInfo *info) {
  const FormulaHost *host = call->context->host;
  memset(info, 0, sizeof *info);
  return host->describe &&
         host->describe(host->state, area->sheet, area->top, area->left, info);
}

static const Area *first_area(const Call *call, int index) {
  return call->args[index].kind == FORMULA_REFERENCE ? call->args[index].as.areas->areas
                                                     : NULL;
}

static Value run_isformula(Call *call) {
  FormulaCellInfo info;
  const Area *area = first_area(call, 0);
  if (!area) {
    return bad_value();
  }
  return value_logical(describe(call, area, &info) && info.formula);
}

static Value formula_text(Call *call, uint32_t skip) {
  FormulaCellInfo info;
  const Area *area = first_area(call, 0);
  if (!area) {
    return bad_value();
  }
  if (!describe(call, area, &info) || !info.formula || info.formula_length < skip) {
    return value_text("", 0);
  }
  return formula_copy_text(call->context->arena, info.formula + skip,
                           info.formula_length - skip);
}

static Value run_formula(Call *call) {
  return formula_text(call, 0);
}

static Value run_expression(Call *call) {
  return formula_text(call, 1);
}

static Value run_n(Call *call) {
  Value number = formula_to_number(call->context, call->args[0]);
  return is_error(number) ? value_number(0) : number;
}

static Value run_t(Call *call) {
  return call->args[0].kind == FORMULA_TEXT ? call->args[0] : value_text("", 0);
}

static Value run_na(Call *call) {
  (void)call;
  return value_error(FORMULA_ERROR_MISSING);
}

static Value run_error(Call *call) {
  int error = formula_error_from(call->args[0].as.text, call->args[0].length);
  return value_error(error ? error : FORMULA_ERROR_VALUE);
}

static Value run_error_type(Call *call) {
  const Value *value = &call->args[0];
  return value->kind == FORMULA_ERROR && value->error <= FORMULA_ERROR_MISSING
             ? value_number(value->error)
             : value_error(FORMULA_ERROR_MISSING);
}

static Value run_type(Call *call) {
  Value value = argument(call, 0);
  if (value.kind == FORMULA_MATRIX) {
    return value_number(64);
  }
  value = formula_scalar(call->context, value);
  return value_number(value.kind == FORMULA_ERROR     ? 16
                      : value.kind == FORMULA_LOGICAL ? 4
                      : value.kind == FORMULA_TEXT    ? 2
                                                      : 1);
}

/* Whether TEXT is WORD, given in lower case. */
static bool says(const Value *text, const char *word) {
  return formula_compare_text(text->as.text, text->length, word, strlen(word)) == 0;
}

static Value constant_text(const char *text) {
  return value_text(text, strlen(text));
}

static Value run_info(Call *call) {
  const Value *topic = &call->args[0];
  const FormulaHost *host = call->context->host;
  if (says(topic, "numfile")) {
    return value_number(host->sheet_count ? host->sheet_count(host->state) : 1);
  }
  if (says(topic, "recalc")) {
    return constant_text("Automatic");
  }
  return value_error(FORMULA_ERROR_MISSING);
}

/* Gnumeric function manual, ATL_LAST(tag), sample real-time data source.
 * Only the embedding host can supply a feed. A tag is never a file name. */
static Value run_atl_last(Call *call) {
  const FormulaHost *host = call->context->host;
  Value tag = call->args[0];
  if (!host || !host->last_value) {
    return value_error(FORMULA_ERROR_MISSING);
  }
  Value result = host->last_value(host->state, tag.as.text, tag.length);
  if (result.kind == FORMULA_EMPTY) {
    return value_error(FORMULA_ERROR_MISSING);
  }
  if (result.kind == FORMULA_NUMBER && !isfinite(result.as.number)) {
    return value_error(FORMULA_ERROR_NUMBER);
  }
  if (result.kind == FORMULA_TEXT &&
      (!result.as.text || result.length > FORMULA_TEXT_LIMIT)) {
    return value_error(FORMULA_ERROR_VALUE);
  }
  return result.kind >= FORMULA_NUMBER && result.kind <= FORMULA_ERROR
             ? result
             : value_error(FORMULA_ERROR_VALUE);
}

/* A document may not read the computer it is opened on. */
static Value run_getenv(Call *call) {
  (void)call;
  return value_error(FORMULA_ERROR_MISSING);
}

static bool contains(const FormulaCellInfo *info, const char *letters) {
  for (uint32_t i = 0; i < info->format_length; i++) {
    if (strchr(letters, info->format[i])) {
      return true;
    }
  }
  return false;
}

static bool has_date(const FormulaCellInfo *info) {
  return formula_format_kind(info->format ? info->format : "", info->format_length) ==
         FORMULA_FORMAT_DATE;
}

/* The letters that CELL("format") uses for common number formats. */
static Value format_letters(Call *call, const FormulaCellInfo *info) {
  char text[4] = {'G', 0, 0, 0};
  if (formula_format_kind(info->format ? info->format : "", info->format_length) ==
      FORMULA_FORMAT_GENERAL) {
    return constant_text("G");
  }
  if (has_date(info)) {
    bool day = contains(info, "dDyY"), seconds = contains(info, "sS");
    bool first_day = info->format_length && (info->format[0] | 32) == 'd';
    return constant_text(day ? (first_day ? "D1" : "D4") : seconds ? "D8" : "D9");
  }
  int places = 0;
  for (uint32_t i = 0; i < info->format_length; i++) {
    if (info->format[i] == '.') {
      while (i + 1 < info->format_length && info->format[i + 1] == '0' && places < 9) {
        places++;
        i++;
      }
      break;
    }
  }
  text[0] = contains(info, "%")    ? 'P'
            : contains(info, "eE") ? 'S'
            : contains(info, "$")  ? 'C'
            : contains(info, ",")  ? ','
                                   : 'F';
  text[1] = (char)('0' + places);
  return formula_copy_text(call->context->arena, text, 2);
}

static Value cell_address(Call *call, const Area *area) {
  FormulaText out = {call->context->arena, NULL, 0, 0, false};
  char digits[FORMULA_NUMBER_TEXT];
  formula_append(&out, "$", 1);
  formula_append_column(&out, area->left);
  formula_append(&out, "$", 1);
  int length = formula_number_text(area->top + 1.0, digits);
  formula_append(&out, digits, (size_t)length);
  return finish_text(&out);
}

static Value run_cell(Call *call) {
  Context *context = call->context;
  const Value *topic = &call->args[0];
  Area own = {context->sheet,  context->sheet, context->row,
              context->column, context->row,   context->column};
  const Area *area = call->count > 1 ? first_area(call, 1) : &own;
  FormulaCellInfo info;
  if (!area) {
    return bad_value();
  }
  describe(call, area, &info);
  Value content = formula_cell(context, area->sheet, area->top, area->left);
  if (says(topic, "address")) {
    return cell_address(call, area);
  }
  if (says(topic, "row")) {
    return value_number(area->top + 1.0);
  }
  if (says(topic, "col") || says(topic, "column")) {
    return value_number(area->left + 1.0);
  }
  if (says(topic, "sheet")) {
    return value_number(area->sheet + 1.0);
  }
  if (says(topic, "contents")) {
    return content;
  }
  if (says(topic, "type")) {
    return constant_text(content.kind == FORMULA_EMPTY  ? "b"
                         : content.kind == FORMULA_TEXT ? "l"
                                                        : "v");
  }
  if (says(topic, "format")) {
    return format_letters(call, &info);
  }
  if (says(topic, "color")) {
    uint32_t color;
    Value loss = value_number(-1);
    formula_format(context->arena, &loss, info.format ? info.format : "",
                   info.format_length, context->from_1904, &color);
    return value_number(color != 0);
  }
  if (says(topic, "parentheses")) {
    return value_number(contains(&info, "("));
  }
  if (says(topic, "prefix")) {
    /* Quotes for left and right, a caret for centred text. */
    return constant_text(content.kind != FORMULA_TEXT ? ""
                         : info.align == 4            ? "\""
                         : info.align == 8            ? "^"
                                                      : "'");
  }
  if (says(topic, "protect")) {
    return value_number(!info.unlocked);
  }
  if (says(topic, "width")) {
    /* In characters of about four and a third points. */
    return value_number(floor((info.width > 0 ? info.width : 48) * 0.23 + 0.5));
  }
  return says(topic, "filename") ? value_text("", 0) : bad_value();
}

static Value run_hyperlink(Call *call) {
  return given(call, 1) ? call->args[1] : call->args[0];
}

static Value run_get_link(Call *call) {
  (void)call;
  return value_text("", 0);
}

const FormulaFunction formula_information_functions[] = {
    {"ATL_LAST", "s", run_atl_last, NULL, true},
    {"CELL", "s|r", run_cell, NULL, false},
    {"ERROR", "s", run_error, NULL, false},
    {"ERROR.TYPE", "e", run_error_type, NULL, false},
    {"EXPRESSION", "r", run_expression, NULL, false},
    {"FORMULA", "r", run_formula, NULL, false},
    {"FORMULATEXT", "r", run_formula, NULL, false},
    {"GET.FORMULA", "r", run_formula, NULL, false},
    {"GET.LINK", "r", run_get_link, NULL, false},
    {"GETENV", "s", run_getenv, NULL, false},
    {"HYPERLINK", "s|v", run_hyperlink, NULL, false},
    {"INFO", "s", run_info, NULL, false},
    {"ISBLANK", "e", run_isblank, NULL, false},
    {"ISERR", "e", run_iserr, NULL, false},
    {"ISERROR", "e", run_iserror, NULL, false},
    {"ISEVEN", "n", run_iseven, NULL, false},
    {"ISFORMULA", "r", run_isformula, NULL, false},
    {"ISLOGICAL", "e", run_islogical, NULL, false},
    {"ISNA", "e", run_isna, NULL, false},
    {"ISNONTEXT", "e", run_isnontext, NULL, false},
    {"ISNUMBER", "e", run_isnumber, NULL, false},
    {"ISODD", "n", run_isodd, NULL, false},
    {"ISREF", "l", run_isref, NULL, false},
    {"ISTEXT", "e", run_istext, NULL, false},
    {"N", "v", run_n, NULL, false},
    {"NA", "", run_na, NULL, false},
    {"T", "v", run_t, NULL, false},
    {"TYPE", "l", run_type, NULL, false},
    {NULL, NULL, NULL, NULL, false}};
