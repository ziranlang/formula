import type { CellReference } from "./reference";

export declare function zx_formula_find_reference(
  text: string,
  from: number,
  sheetNames: string[]
): CellReference | null;

export declare function zx_formula_relocate(
  text: string,
  rows: number,
  columns: number
): string;

export declare function zx_formula_sheet_prefix(name: string): string;

export declare function zx_formula_column_name(column: number): string;
