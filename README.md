# Formula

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
