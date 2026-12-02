# Word layout expansion

Current priorities are row splitting, repeated table headers, floating images
with text wrapping, preservation of unsupported DOCX content, and Word fidelity
testing on at least 500 diverse documents. Table placement/styles, other image
commands, rich furniture and column features follow this work.

## Buildable increments

1. Table row fragments and repeated leading header rows: model, editor, DOCX,
   native persistence, real layout/rendering, hit testing, UI and Word measurements.
2. Floating image anchors and wrapping through the model, formats, pagination,
   renderer and editor. Include exclusion geometry in incremental layout state.
3. Preserve unsupported DOCX content. Verify exact no-edit behavior first, then
   verify controlled edits and detect Word reopen or repair failures.
4. Expand the controlled corpus across independent feature families and their
   interactions. Count documents with verified authoritative Word references.
5. Remeasure 068, 111 and 089 against those references and fix diagnosed causes.
   Run the existing corpus warning loop after each increment.

Native additions are grouped into WFG23 where required, with older readers retained.
Each increment needs meaningful regression tests, six CTest suites, zero corpus
warnings, an honest matrix/status/handoff update and a PR. Merge and publication
remain separate from implementation and require the existing approvals.

## Current implementation

Started on `codex/word-pagination-0621`. Row pagination currently treats a complete
row/vertical-merge group as one unit, rejecting a row taller than the page. The
first change replaces this indivisible placement with line-safe cell fragments.
Repeated headers must remain linked to their source content and must not create
duplicate editable paragraphs. Exact row heights retain clipping semantics.
