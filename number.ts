import { zx_formula_number_text } from "./number.c";

// Cell number text with fifteen significant digits, like C's %.15g.
export const numberText = zx_formula_number_text as (value: number) => string;
