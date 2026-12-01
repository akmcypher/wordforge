# 0.6.20 table geometry and controls

The approved increment adds cell padding, automatic/minimum/exact row heights,
and top/centre/bottom vertical alignment, measured against Word's own PDF export.
Keep one model and layout path; group persistent additions into WFG22. Preserve
existing native defaults (4 pt padding, 24 pt minimum rows); resolve Word's
different defaults on DOCX import. Per-cell geometry overrides are resolved
from table defaults. Rows remain unsplit. Exact rows clip overflowing content.

Implementation contract: `CellPadding {top,right,bottom,left}` defaults to 4;
`CellVerticalAlignment {Top,Center,Bottom}`; `RowHeightRule {Auto,AtLeast,Exact}`;
`RowHeight {rule,points}`; `CellFormat {row,column,padding,alignment}`.
Table adds `padding`, `minimumRowHeight` (24 for native defaults), `rowHeights`
(empty or one per row), `cellFormats` (sparse, resolved full cell formatting),
`paddingAt`/`alignmentAt`. Editor adds `setCellPadding`, `setCellVerticalAlignment`,
`setRowHeight`. Public geometry is finite and bounded; mutations use transactions.

1. Generate Word fixtures for default/custom padding, row rules and alignment.
2. Add model/editor/layout regressions; implement geometry, invalidation and
   clipping. Move formatting with cells and rows on insert/delete/merge/split.
3. Extend DOCX reader/writer and WFG22 parser/writer, with round-trip tests.
4. Add desktop controls with undo and integration coverage.
5. Measure fixtures and corpus, run Windows/Ubuntu six-suite checks and framework
   checks, update matrix/status/handoff, prepare 0.6.20 and open a PR.

Do not claim full visual parity. Record remaining measured offsets and blockers.
Long-document pitch and pagination are investigated after table measurements;
only changes backed by Word measurements belong in this increment.
