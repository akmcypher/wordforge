# 0.6.19: paragraph spacing inside cells

Word COM measurements show the larger of adjacent before/after spacing inside
cells, as in body text. The body fix in 0.6.18 left cell layout adding both.
Use each visible cell box's preceding paragraph to compute the overlapped gap;
retain the first before and last after. Covered empty merge paragraphs must not
become spacing predecessors. Reuse the effective contextual-spacing values.
No model, format or cell-padding change is needed.

1. Add a regression for both dominant sides, separate cells and row height.
   Run it against the unchanged engine and record failure.
2. Correct the cell measurement path, shared by row sizing and placement.
3. Verify contextual spacing, merged cells and incremental/fresh composition;
   run all six suites on Windows and Ubuntu, framework and corpus checks.
4. Compare Word-native PDFs at all three DPIs and corpus geometry against
   0.6.18. Record limitations, prepare version 0.6.19 and open a PR.

Alternative: unify body/cell pagination. Rejected for this increment because
body page-top suppression differs from cell boundaries; the small common rule
is overlap, while the predecessor belongs to the cell box rather than the body.
Public release and stable promotion remain separate from this feature PR.
