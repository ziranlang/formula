import { native } from "ziran/host";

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
export const findReference: (
  text: string,
  from: number,
  sheetNames: string[]
) => CellReference | null = native("formula.findReference");

// The formula as it reads after its cell moves: relative parts follow the
// move, $-fixed parts stay and a reference pushed off the sheet becomes #REF!.
export const relocate: (text: string, rows: number, columns: number) => string =
  native("formula.relocate");

// `Name!`, or `'Quoted ''name'''!` when the sheet name needs quotes.
export const sheetPrefix: (name: string) => string = native("formula.sheetPrefix");

// Column letters: A to Z, then AA onwards.
export const columnName: (column: number) => string = native("formula.columnName");
