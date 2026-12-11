import {
  zx_formula_find_reference,
  zx_formula_relocate,
  zx_formula_sheet_prefix,
  zx_formula_column_name
} from "./reference.c";

// Cell and range references inside spreadsheet formula text. Offsets are
// UTF-16 positions; rows and columns are zero based.
export interface CellReference {
  start: number;
  end: number;
  // -1 without a sheet prefix, -2 when the prefix names no listed sheet.
  sheet: number;
  firstRow: number;
  firstColumn: number;
  lastRow: number;
  lastColumn: number;
}

// The next reference at or after `from`, skipping string literals and names.
export const findReference = zx_formula_find_reference as (
  text: string,
  from: number,
  sheetNames: string[]
) => CellReference | null;

// The formula as it reads after its cell moves: relative parts follow the
// move, $-fixed parts stay and a reference pushed off the sheet becomes #REF!.
export const relocate = zx_formula_relocate as (
  text: string,
  rows: number,
  columns: number
) => string;

// `Name!`, or `'Quoted ''name'''!` when the sheet name needs quotes.
export const sheetPrefix = zx_formula_sheet_prefix as (name: string) => string;

// Column letters: A to Z, then AA onwards.
export const columnName = zx_formula_column_name as (column: number) => string;
