// Bounded integer expressions without eval or a platform-specific interpreter.
interface Parser {
  text: string;
  at: number;
  ok: boolean;
  values: Record<string, number>;
  limit: number;
  operands: number[];
  operandCount: number;
  operators: string[];
  operatorCount: number;
}

const binaryTokens = [
  "||",
  "or",
  "&&",
  "and",
  "==",
  "!=",
  "<=",
  ">=",
  "<",
  ">",
  "=",
  "+",
  "-",
  "*",
  "/",
  "%"
];

function letter(code: number): boolean {
  return (code >= 65 && code <= 90) || (code >= 97 && code <= 122) || code === 95;
}

function digit(code: number): boolean {
  return code >= 48 && code <= 57;
}

function skip(p: Parser) {
  while (
    p.at < p.text.length &&
    (p.text.charAt(p.at) === " " || p.text.charAt(p.at) === "\t")
  ) {
    p.at++;
  }
}

function take(p: Parser, token: string): boolean {
  skip(p);
  const end = p.at + token.length;
  if (
    p.text.slice(p.at, end) !== token ||
    (letter(token.charCodeAt(0)) &&
      (letter(p.text.charCodeAt(end)) || digit(p.text.charCodeAt(end))))
  ) {
    return false;
  }
  p.at = end;
  return true;
}

function clamp(p: Parser, value: number): number {
  return Math.max(-p.limit, Math.min(p.limit, value));
}

function primary(p: Parser): number {
  skip(p);
  if (p.at >= p.text.length) {
    p.ok = false;
    return 0;
  }
  if (digit(p.text.charCodeAt(p.at))) {
    let value = 0,
      count = 0;
    while (digit(p.text.charCodeAt(p.at))) {
      if (count < 10) {
        value = value * 10 + p.text.charCodeAt(p.at) - 48;
      }
      count++;
      p.at++;
    }
    if (count > 9) {
      p.ok = false;
    }
    return value;
  }
  if (letter(p.text.charCodeAt(p.at))) {
    const start = p.at;
    while (letter(p.text.charCodeAt(p.at)) || digit(p.text.charCodeAt(p.at))) {
      p.at++;
    }
    const name = p.text.slice(start, p.at),
      value = p.values[name];
    if (typeof value === "number") {
      return value;
    }
  }
  p.ok = false;
  return 0;
}

function precedence(operator: string): number {
  if (operator === "(") {
    return 0;
  }
  if (operator === "or" || operator === "||") {
    return 1;
  }
  if (operator === "and" || operator === "&&") {
    return 2;
  }
  if (operator === "not") {
    return 3;
  }
  if (operator === "+" || operator === "-") {
    return 5;
  }
  if (operator === "*" || operator === "/" || operator === "%") {
    return 6;
  }
  if (operator === "negate") {
    return 7;
  }
  return 4;
}

function binary(p: Parser): string {
  for (let index = 0; index < binaryTokens.length; index++) {
    if (take(p, binaryTokens[index])) {
      return binaryTokens[index];
    }
  }
  p.ok = false;
  return "";
}

function reduce(p: Parser) {
  const operator = p.operators[--p.operatorCount],
    unary = operator === "not" || operator === "negate";
  if (p.operandCount < (unary ? 1 : 2)) {
    p.ok = false;
    return;
  }
  if (unary) {
    const at = p.operandCount - 1,
      value = p.operands[at];
    p.operands[at] = operator === "not" ? (value === 0 ? 1 : 0) : -value;
    return;
  }
  const right = p.operands[--p.operandCount],
    at = p.operandCount - 1,
    left = p.operands[at];
  let value = 0;
  if (operator === "+") {
    value = clamp(p, left + right);
  } else if (operator === "-") {
    value = clamp(p, left - right);
  } else if (operator === "*") {
    value = clamp(p, left * right);
  } else if (operator === "/") {
    value = right === 0 ? 0 : Math.floor(left / right);
  } else if (operator === "%") {
    value = right === 0 ? 0 : left - Math.floor(left / right) * right;
  } else if (operator === "=" || operator === "==") {
    value = left === right ? 1 : 0;
  } else if (operator === "!=") {
    value = left !== right ? 1 : 0;
  } else if (operator === "<") {
    value = left < right ? 1 : 0;
  } else if (operator === "<=") {
    value = left <= right ? 1 : 0;
  } else if (operator === ">") {
    value = left > right ? 1 : 0;
  } else if (operator === ">=") {
    value = left >= right ? 1 : 0;
  } else if (operator === "and" || operator === "&&") {
    value = left !== 0 && right !== 0 ? 1 : 0;
  } else if (operator === "or" || operator === "||") {
    value = left !== 0 || right !== 0 ? 1 : 0;
  }
  p.operands[at] = value;
}

export function evaluate(
  text: string,
  values: Record<string, number>,
  limit: number
): { ok: boolean; value: number } {
  const p: Parser = {
    text,
    values,
    at: 0,
    ok: text.length > 0 && text.length < 256,
    limit,
    operands: [],
    operandCount: 0,
    operators: [],
    operatorCount: 0
  };
  // Explicit stacks keep nested expressions within the input's length bound.
  const comparisons: boolean[] = [];
  let depth = 0,
    compared = false,
    expected = true,
    allowNot = true;
  while (p.ok) {
    skip(p);
    if (p.at === text.length) {
      break;
    }
    if (expected) {
      if (take(p, "(")) {
        comparisons[depth++] = compared;
        compared = false;
        allowNot = true;
        p.operators[p.operatorCount++] = "(";
      } else if (allowNot && (take(p, "!") || take(p, "not"))) {
        p.operators[p.operatorCount++] = "not";
      } else if (take(p, "-")) {
        p.operators[p.operatorCount++] = "negate";
        allowNot = false;
      } else {
        p.operands[p.operandCount++] = primary(p);
        expected = false;
      }
      continue;
    }
    if (take(p, ")")) {
      while (p.ok && p.operatorCount > 0 && p.operators[p.operatorCount - 1] !== "(") {
        reduce(p);
      }
      if (p.operatorCount === 0 || depth === 0) {
        p.ok = false;
      } else {
        p.operatorCount--;
        compared = comparisons[--depth];
      }
      continue;
    }
    const operator = binary(p),
      rank = precedence(operator);
    if (!p.ok || (rank === 4 && compared)) {
      p.ok = false;
      break;
    }
    if (rank === 4) {
      compared = true;
    }
    if (rank < 3) {
      compared = false;
    }
    while (
      p.ok &&
      p.operatorCount > 0 &&
      precedence(p.operators[p.operatorCount - 1]) >= rank
    ) {
      reduce(p);
    }
    p.operators[p.operatorCount++] = operator;
    expected = true;
    allowNot = rank < 3;
  }
  if (expected || depth !== 0) {
    p.ok = false;
  }
  while (p.ok && p.operatorCount > 0) {
    reduce(p);
  }
  return {
    ok: p.ok && p.at === text.length && p.operandCount === 1,
    value: p.operandCount > 0 ? p.operands[0] : 0
  };
}
