# 0.6.18 slice: body paragraph spacing

Word COM (16.0.20625) measured three Arial 12 pt paragraphs with 12 pt before,
8 pt after and single spacing at y=84, 109.70, 135.45 pt. Adjacent spacing is
max(after, before), and the first paragraph retains before spacing. Wordforge
currently sums the two and suppresses before spacing on the first paragraph.

Use one calculation of the extra before spacing beyond the preceding after,
with contextual spacing applied first. Apply it to ordinary body placement and
keep-group reservation, and put its value in the pagination key. Leave table
cell spacing for a separately measured increment. Do not change the model or
native format. Check section and explicit/automatic page boundaries.

Regression tests must fail first, then prove gaps, keep reservation, contextual
spacing and incremental/fresh layout agreement. Measure Word PDFs with the
existing harness, run all six suites and the corpus warnings loop, and open a PR
with evidence and remaining limits. Release preparation follows green CI and
review; this request targets 0.6.18 but does not promote a new release yet.
