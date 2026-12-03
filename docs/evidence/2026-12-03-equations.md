# Equations, 2026-12-03

Equations are runs in the document model. Each one stores its linear form, a subset of the
UnicodeMath linear format Word accepts when typing an equation: fractions, scripts, roots,
brackets (including Word's invisible 〖〗), n-ary operators with limits, matrices, quoted
text and `\alpha`-style keywords. It also records whether the equation is a display or an
inline equation. The structure is parsed from the linear form for layout and for OMML, so the
linear text alone is the content. The parser reads Word's own linear forms the way Word does.
A script on a run of letters belongs to its last letter (`πr^2`). A fraction takes the
operands beside it whole (`n(n+1)/2`, `/2a`). Repeated scripts nest (`2^3^4`).

- **Layout:** Cambria Math, mathematical italic variables, upright function names, operator
  and relation spacing, and fraction bars and radicals drawn as rules. Delimiters and n-ary
  operators are scaled to their content. Display equations set limits above and below and,
  alone in a left-aligned paragraph, are centred as Word centres them.
- **DOCX:**
  - `m:oMath` and `m:oMathPara` import as equations.
  - Accents, bars, group characters, boxes, pre-scripts, equation arrays and lower and upper
    limits are simplified to their content, with a warning.
  - Export writes OMML.
- **Native:** WFG24 is written only for documents with equations.
- **Editing:** Insert → Equation (Alt+=) and Edit equation use a dialog that validates the
  linear form, with a display option. Changes are undoable.
- **Other formats:** RTF, ODT, Markdown, HTML and DOC export refuse documents with equations.
  MathML is not implemented.

## Verification

- `tests/fixtures/equations-word.docx` was made by Microsoft Word 16.0.20625
  (`tools/fidelity/make-equation-fixture.ps1`). It holds five display equations (quadratic
  formula, a sum with limits, an integral, a 2×2 matrix in brackets and a cube root) and an
  inline equation inside a sentence.
- Word's linear form of each equation (`equations-word.word.json`), read by Wordforge's
  parser, gives the same structure as Wordforge's OMML import. This is checked by format
  test `Equations.ImportsWordEquationsWithTheStructureWordReads`.
- `tools/fidelity/check-equation-export.ps1` exports the fixture through Wordforge. Word
  16.0.20625 opened the copy and read back all six equations with the same type and linear
  form as from its own file.
- All 6 test suites pass on Windows ARM64. The 114-document DOCX corpus converts with no
  warnings.
- A page render of the fixture (`render-png`) was inspected. It is not a pixel comparison
  with Word.

This does not cover equations Word builds with structures outside the subset above, MathML,
equation numbering or Ubuntu packaging.
