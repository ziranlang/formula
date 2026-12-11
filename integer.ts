import { zx_formula_evaluate } from "./integer.c";

// Bounded integer expressions without eval or a platform-specific interpreter.
export const evaluate = zx_formula_evaluate as (
  text: string,
  values: Record<string, number>,
  limit: number
) => { ok: boolean; value: number };
