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

export interface AxisEdit {
  local: boolean;
  rows: boolean;
  start: number;
  count: number;
}
