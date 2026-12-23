// Generated from the ZX01 image descriptor table.
export type FormulaCells = (arg0: number, arg1: number, arg2?: string) => FormulaValue;
export type FormulaValue = number | string | boolean | null | FormulaError;

export interface FormulaError {
  error: string;
}

export declare function calculateArray(
  arg0: string,
  arg1?: FormulaCells
): FormulaValue | FormulaValue[][];

export declare function calculate(arg0: string, arg1?: FormulaCells): FormulaValue;
