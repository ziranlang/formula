# Formula

`ziran/formula/calculate` calculates spreadsheet formulas. Syntax and functions
follow OpenFormula (ODF 1.3 part 4).

- `calculate(formula, cells?)` returns a number, text, logical value or an error
  such as `{ error: "#DIV/0!" }`. `cells(row, column)` supplies the values of cells,
  counted from zero. A cell of another sheet arrives as `cells(row, column, sheet)` with
  the name from the formula. Ranges over several sheets give `#REF!` here.
- `calculateArray(formula, cells?)` calculates an array formula and returns its rows.

```ts
import { calculate } from "ziran/formula/calculate";

calculate("=SUM(A1:A3)*2", (row) => row + 1);
// 12
```

A function that is known but not there yet gives `#UNSUPPORTED!`. The engine itself is
plain C99 behind `engine.h` and needs no ZX runtime. `tests/run.py` builds it with the
system compiler and calculates the files in `tests/cases`.

`ziran/formula/reference` exports the portable C99 reference parser and editor.
Positions in text count UTF-16 code units. Sheet coordinates are zero-based.

- `findReference(text, from, sheetNames)` returns the next A1 reference with
  normalized selection bounds, or `null`. Sheet `-1` is local and `-2` is an
  explicit name absent from `sheetNames`.
- `relocate(text, rows, columns)` moves relative coordinates for a copy or fill.
- `shiftReferences(text, target, edit)` moves absolute and relative coordinates
  when the sheet changes. Set `rows` for row edits and `local` when the formula
  belongs to `target`. Positive `count` inserts before `start`, negative `count`
  deletes from `start`. An invalid edit throws. A partially deleted range keeps
  the surviving endpoints in source order. Deleted or out-of-bounds references
  become `#REF!`.
- `rewriteSheet(text, target, name)` renames qualified references or turns them
  into `#REF!` when `name` is `null`. Both structural operations skip quoted
  strings and leave text without a leading `=` alone.
- `sheetPrefix(name)` quotes a sheet name as needed and appends `!`.
  `columnName(column)` converts a column index to its A1 label.

```ts
import { shiftReferences } from "ziran/formula/reference";

shiftReferences("=$A$4:A1", "Sales", { local: true, rows: true, start: 1, count: -2 });
// =$A$2:A1
```

`ziran/formula/number` provides `numberText` for fifteen-significant-digit
cell values. `ziran/formula/integer` evaluates bounded integer expressions.

## Direct C99 consumers

`axis.h` shifts zero-based indices and clips inclusive intervals. Callers check
sheet bounds before applying edits. `decimal.h` constructs bounded decimal
patterns and counts required and optional fractional positions in plain numeric
masks. Callers supply the buffer and the precision limit. These headers need
only C99 standard headers. Document storage, archive parsing, style lookup and
file operations belong to their respective providers.

## Regular expressions

The three Excel functions use the portable `ziran/text` matcher already pinned
by Formula. They accept a final case argument of `0` (sensitive, the default)
or `1` (ASCII case folding).

- `REGEXTEST(text, pattern, [case])` returns a logical value.
- `REGEXEXTRACT(text, pattern, [mode], [case])` returns the first match as text
  (`0`), a row of non-overlapping matches (`1`) or a row of captures from the
  first match (`2`). Missing optional captures give empty text. No match or
  no capture groups in mode `2` gives `#N/A`.
- `REGEXREPLACE(text, pattern, replacement, [occurrence], [case])` replaces all
  matches (`0`), counts from the start for positive integers and from the end
  for negative integers. An absent occurrence leaves the input unchanged.
  Use `$0` for the match, `$1` through `$31` for existing captures and `$$`
  for a dollar sign. Empty matches advance one character, including one final
  match at the end when the pattern permits it.

This is a subset of Excel's PCRE2 syntax. It includes literals, anchors,
classes, alternation, greedy and lazy repeats, captures, `(?:...)` and pattern
backreferences `\1` through `\9`. Lookaround, named groups, inline flags and
Unicode properties are unavailable. Matching operates on UTF-8 bytes, so dot,
classes and quantifiers can behave differently on non-ASCII text. Matches and
captures that split a character give `#VALUE!`.

Invalid options, rejected patterns, nonexistent replacement groups during
expansion and exceeded limits give `#VALUE!`. Each text argument and result
is limited to 1 MiB. The matcher allows 31 captures, 128 classes, 2,048 nodes
and 200,000 steps per starting position. A call allows 8,388,608 steps across
searches and replacement expansion, including any second pass to fill a row
or count from the end.

## Numerical compatibility limits

A synthetic `ssconvert --recalc` comparison with Gnumeric 1.12.57 found
these differences. The formula tests use the following conventions.

- `OPT_BS` returns the discounted intrinsic payoff at zero volatility or
  expiry. At equal forward and strike this is zero. Gnumeric returned
  `#NUM!` for those ties and a negative call price for a negative volatility.
  Formula rejects negative volatility.
- `CUM_BIV_NORM_DIST` uses the exact one-dimensional distribution at
  correlation 1 or −1. Gnumeric returned `#NUM!` at 1 for `(0,0)` and `(1,2)`.
- `RAYLEIGHTAIL` and `RANDRAYLEIGHTAIL` reject negative radius thresholds.
  Gnumeric accepted them, including a negative density at `(-0.5,-1,2)`.
- Bessel functions truncate nonnegative orders and allow up to 1,000,000.
  Larger orders return `#NUM!` to bound recurrence work.

## Optional tag feed

`ATL_LAST(tag)` asks `FormulaHost.last_value` for the current scalar on each
recalculation. A host supplies the callback explicitly and controls the visible
tags. A missing feed or tag gives `#N/A`. The default calculator opens no pipe,
file or network connection. `GETENV` remains isolated and `DDE` unsupported.
