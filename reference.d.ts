// Generated from the ZX01 image descriptor table.
export interface AxisEdit {
  local: boolean;
  rows: boolean;
  start: number;
  count: number;
}

export interface CellReference {
  start: number;
  end: number;
  sheet: number;
  firstRow: number;
  firstColumn: number;
  lastRow: number;
  lastColumn: number;
}

export declare function shiftReferences(
  arg0: string,
  arg1: string,
  arg2: AxisEdit
): string;

export declare function rewriteSheet(
  arg0: string,
  arg1: string,
  arg2: string | null
): string;

export declare function columnName(arg0: number): string;

export declare function sheetPrefix(arg0: string): string;

export declare function relocate(arg0: string, arg1: number, arg2: number): string;

export declare function findReference(
  arg0: string,
  arg1: number,
  arg2: string[]
): CellReference | null;
