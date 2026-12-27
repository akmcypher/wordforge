# Actual capability and compatibility

2026-11-13. Starting published baseline: 32b1461. The 0.4 DOCX/handoff commits extend it.
These are capability statements, not production-readiness checkmarks.

The [0.6.22 compatibility ledger](docs/compat/0.6.22.md) records supported
formats, import and export direction, and outstanding editing targets.

RTF and Markdown now have partial import and export coverage in the 0.6.22
development branch. See the release ledger for the supported subsets.

ODT paragraphs, headings, basic formatting, whitespace and web/mail hyperlinks
have editable import and guarded export in the development branch. OTT imports
as a copy. Lists, tables, images, notes, custom page layout and other unsupported
features warn on import or refuse export. This is partial compatibility.

The 0.6.22 development branch adds explicit TXT encoding selection and
plain-text export with source encoding, byte-order mark and mixed line endings.
See the release ledger for conversion limits.

DOCM and DOTM keep VBA parts as inert bytes on the development branch. Guarded
saves retain the original package after no edits or one uniquely mapped
plain-text edit, using the matching extension. Word reopened one unchanged
DOCM and one unchanged DOTM without installed VBA projects. Reopen with a
VBA project remains unverified.

Picture replacement and resolution-based compression in 0.6.22 preserve the
selected picture's dimensions and floating placement. PNG resource changes
use the existing WFG and DOCX representations.

2026-11-19 addition (PR #40, merged in v0.6.9): left/centre/right paragraph tab stops
and dots through styles, WFG14 and DOCX; TOCs use right-aligned page numbers.
Custom automatic intervals stay in DOCX settings but display at 36 pt with a warning.
Decimal/bar tabs, other leaders, RTL-specific geometry and a ruler are unsupported.
Windows six-suite and six-document Word structural checks passed; interactive/visual
parity remains unverified. See `docs/evidence/2026-11-19-tabs-acceptance.md`.
2026-11-20 branch addition: paragraph keep-with-next and keep-lines in the style
cascade, native WFG15, DOCX and Format panel. Explicit style/direct overrides retain
their presence, including false; inherited paragraphs remain inherited after DOCX
export. Text grouping handles columns, continuous sections and footnote reservation.
Table-boundary keep-next stays preserved with an import warning; it is not laid out.
Incremental/background pagination remains unsupported. The tabs/keeps integration
shipped in v0.6.9. See the pagination evidence.

2026-11-22 feature branch: widow/orphan control follows paragraph styles, direct
formatting, WFG16, DOCX and the Format panel. Native defaults stay off; DOCX omission
through the entire hierarchy defaults on, and export explicitly represents the native
default. Measured line/note reservations protect opening and closing pairs where
feasible; explicit breaks and feasible keep groups take priority. Three-line paragraphs
stay whole when possible. Impossible constraints relax. Rows remain unsplit; table-boundary
keeps, incremental/background layout and full Word visual parity remain open.
This feature has not been publicly released. See `docs/evidence/2026-11-22-widow-orphan.md`.

2026-11-22 typography feature: normal/superscript/subscript through paragraph and
character styles, direct formatting, WFG17 and DOCX vertAlign; Format menu/panel,
shortcuts, undo and HTML clipboard. Stored font size stays nominal; display uses
65% scaling with a -0.38 em/+0.20 em baseline offset. This is an approximation,
not Word visual certification. Arbitrary numeric baseline shifts, language/feature
controls and variable-font configuration remain open. WFG17 needs the newer reader.
See `docs/evidence/2026-11-22-baseline-text.md`. Not publicly released.

| Area | Starting baseline | Current additions through 0.6 | Major remaining requirement |
|---|---|---|---|
| Native stack | C++20, Qt6, Skia, HarfBuzz, FreeType, ICU | libzip for DOCX | Preserve architecture while extending semantics |
| Model | Paragraphs/runs, in-session IDs, revisions, undo | Durable IDs, grouped transactions, bookmarks, typed text/image runs and shared PNG resources | Typed sections/blocks, remaining inline kinds, style cascade |
| Layout | Wrapping, pages, measurement cache, caret mapping | No layout v2 | Incremental checkpoints/pagination, tables, sections, background cancellation |
| Typography | Real multilingual shaping and fallback | OOXML formatting mapping | Language/feature controls, variable fonts, full visual navigation validation |
| Native format | WFG1, Unicode/style round trips, atomic save | WFG11 indents/justification; WFG2 IDs; WFG3 bookmarks (WFG19: bookmark ranges, even-page headers, cell borders; WFG20: first-page headers); WFG4 PNG ZIP; WFG1/2/3/4/5 readers; WFG5 table foundation | Rich-tree schema and resource integrity |
| DOCX | Absent | Transitional and Strict OOXML, .docm/.dotx/.dotm; left, first-line/hanging and right indents (list levels from numbering); list numbering definitions both ways (nine levels with decimal, letter, Roman, bullet and none formats, label templates such as `%1.%2.`, starts and start overrides, separate lists numbered separately, Symbol/Wingdings bullets shown as Unicode; other level options warn) and justified text both ways; text/styles (custom paragraph and character styles both ways)/lists/page setup, editable-copy import; DrawingML PNG and table export; table import and export with merged cells, column widths, a table border plus each cell side's own (from the cell, the table's borders and its style's regions; the wider line wins on a shared side), single, dashed, dotted and double lines and diagonal cell borders both ways and cell shading (nested flattened, ≤10 columns); Word table styles applied on import (whole-table, banded, first/last row and column and corner shading, text and paragraph formatting, style borders, including those of its regions; saved back as direct formatting, the style name isn't kept); contextual spacing (no space between same-style paragraphs) and character spacing both ways; single, double, thick, dotted, dashed and wavy underlines both ways (dot-dash and words-only approximated); all caps and small caps both ways (small caps synthesised at 80%); style and default options Wordforge doesn't read (kerning, ligatures, outline levels, borders and others in `pPr`/`rPr`) kept and written back into the same styles, warning only for those that change what is shown; a document grid without a type is ignored, as it changes nothing and picture import (any Qt format → PNG, floating placed inline) ; default, even-page and first-page header/footer text with PAGE/NUMPAGES fields both ways (with Word's "different odd and even pages" and "different first page" settings; the first page is the document's, Word's first section's title page); bookmarks (places and ranges, hidden `_` bookmarks hidden in the dialog) both ways, names Word would reject renamed with their links; document properties, theme, settings, font table and custom XML kept byte for byte; footnotes, endnotes and comments both ways (plain text); hyperlinks (web/mail/bookmark targets) both ways; exact and minimum line heights both ways; fonts taken from the Word theme (heading or body font) keep that reference both ways, in runs and styles; Word theme colours (themeColor/Shade/Tint) and Word's own Normal/Title/Heading definitions kept; tracked insertions and deletions of text both ways (w:ins/w:del, moves as insert/delete) with the Track Changes setting fields (TOC, PAGEREF, PAGE, HYPERLINK...) kept as anchored ranges with their result text and a TOC that Wordforge can rebuild; sections with their own size, orientation, four margins (top, bottom, left, right) and equal columns (next-page and continuous starts) both ways | Body-level unknown content, tracked paragraph-mark, formatting and table changes, formatted footnotes/comments, comment replies, border styles other than single, dashed, dotted and double lines, the table style name, row heights, floating pictures, sections, formatted headers, per-section headers/fields/revisions, real Word/LO visual corpus |
| Editing | Ribbon, basic formatting, multilevel lists (indent changes the level), search/replace, plain clipboard | DOCX workflow; bookmarks; PNG/JPEG insert, aspect resize, delete/undo, save/reopen; table controls, merged cells, column widths; HTML copy/paste; Hunspell spell check; printing; word count | Drag-resize columns, row heights, floating/wrap/crop, grammar |
| Advanced content | Absent | Absent | Comments, track changes, TOC, footnotes, equations, citations |
| Rendering | Retained CPU pages, raster cache, overlays, PDF | Existing renderer reused | Printing, background rendering, richer document objects |
| Reliability | Atomic saves, basic 30s snapshots, recovery locks | Import-copy and failed-open tests | User-document locking, backup retention, configurable limits, fault campaigns |
| Accessibility | Native widgets and basic keyboard/IME | No new accessibility subsystem | Screen-reader document semantics and assistive-tech testing |
| Performance | Synthetic core/layout/render/desktop benchmarks | No DOCX benchmark yet | Real corpus, P95/P99, full editing/open/save targets |
| Tests | Five suites; 44 cases | 85 cases total, DOCX/identity/transaction/anchor regressions | Fuzz/property/visual/performance regression corpus |
| Distribution | ARM64 dev builds; unsigned ARM64 Snap packed, unpacked launch | Packaging recipe updated, not rebuilt as 0.4 | Installed/full-confinement proof, x64 platforms, signed installers, updates |

The core contains useful building blocks. It does not implement the master
directive's production-grade model, layout, interoperability or feature scope.

## DOCX feature levels

<!-- docx-matrix:begin (generated by tools/fidelity/matrix.py) -->
45 features. Round-trip certified: 0. Word-verified (partly or wholly): 21. `?` means not measured, `—` means no.

| Feature | parsed | in model | rendered | editable | exported | word verified | roundtrip certified | Note |
|---|---|---|---|---|---|---|---|---|
| `text.runs` | yes | yes | yes | yes | yes | partial | — | measured on 114 corpus documents (2026-11-29): 99.9% of words in the same font, 98.9% of line starts and 96.8% of words on the same page as Word; vertical offsets remain |
| `text.font-resolution` | yes | yes | yes | yes | yes | partial | — | faces chosen by Word's family name (name ID 1) with normal width and weight; Microsoft 365 cloud fonts found on Windows. Verified for Aptos body text only. No Word font-substitution table for missing fonts |
| `text.line-metrics` | yes | yes | yes | yes | yes | partial | — | line height from unrounded OS/2 metrics as Word: typo metrics with USE_TYPO_METRICS, else Windows metrics plus external leading. Verified for Aptos multiple spacing; exact and at-least rules, and the place of external leading, not measured |
| `text.line-breaking` | yes | yes | yes | yes | yes | partial | — | UAX #14 breaks; trailing spaces hang past the margin as in Word. 100% of Word's line starts on the 10 measured documents; justification, hyphenation and East Asian rules not measured |
| `char.basic` | yes | yes | yes | yes | yes | ? | — | structurally compared by word-fidelity.ps1 (sampled words); not visually measured |
| `char.underline-styles` | yes | yes | partial | yes | yes | ? | — | single, double, thick, dotted, dashed, wavy; heavy and long variants mapped to the nearest; dot-dash and words-only approximated |
| `char.vertical-align` | yes | yes | partial | yes | yes | ? | — | 65% size with approximate offsets |
| `char.spacing` | yes | yes | yes | yes | yes | ? | — |  |
| `char.kerning-ligatures` | partial | — | — | — | partial | ? | — | kept in style properties and written back; HarfBuzz always applies the font's default kerning and ligatures whatever the document asks |
| `para.alignment` | yes | yes | yes | yes | yes | ? | — |  |
| `para.indents` | yes | yes | yes | yes | yes | partial | — | 020/021-indents measured: same line starts as Word |
| `para.spacing` | yes | yes | yes | yes | yes | partial | — | Body and cell before/after spacing overlaps (larger wins); the first paragraph keeps before spacing. Word-measured with Arial body and cell fixtures. Cell insets, remaining vertical offsets and page-top behavior remain open |
| `para.contextual-spacing` | yes | yes | yes | yes | yes | ? | — |  |
| `para.tabs` | partial | partial | partial | partial | partial | ? | — | left, centre and right stops with dot leaders; decimal and bar tabs and other leaders unsupported |
| `para.keeps-widows` | yes | yes | yes | yes | yes | ? | — |  |
| `para.page-breaks` | yes | yes | yes | yes | yes | partial | — | 025-027-pagebreak: same page count and page for every paragraph as Word |
| `styles.paragraph-character` | yes | yes | yes | yes | yes | ? | — |  |
| `styles.table` | yes | partial | yes | — | partial | ? | — | applied on import, saved as direct formatting; the style name is not kept |
| `theme.colors` | yes | yes | yes | partial | yes | ? | — |  |
| `lists` | yes | yes | yes | yes | yes | ? | — | nine levels, common formats; numbering through styles and some level options unsupported |
| `tables.basic` | yes | yes | yes | yes | yes | partial | — | Word-native table geometry fixtures cover padding, height and vertical alignment; at most 10 columns |
| `tables.nested` | yes | yes | partial | yes | yes | partial | — | up to 8 deep; they fill their cell, header rows do not repeat; 16 generated documents measured |
| `tables.merge-borders-shading` | yes | yes | partial | partial | yes | ? | — | single, dashed, dotted, double and diagonal borders; other border styles drawn single with a warning |
| `tables.row-height` | yes | yes | yes | yes | yes | partial | — | automatic, minimum and exact; exact overflow clipped, rows unsplit |
| `tables.cell-padding` | partial | yes | yes | yes | yes | partial | — | four sides in points, inherited values resolved; unsupported units warn |
| `tables.vertical-alignment` | partial | yes | yes | yes | yes | partial | — | top, centre and bottom; distributed alignment warns |
| `tables.row-splitting` | yes | yes | yes | yes | yes | partial | — | rows continue across pages at each cell's line boundaries, merged rows one by one; exact rows stay together; 22 generated tables measured |
| `tables.repeating-headers` | yes | yes | yes | yes | yes | partial | — | leading header rows repeat, stay with the row below and split only when taller than a page; generated tables measured |
| `pictures.inline` | yes | yes | yes | yes | yes | ? | — | stored as PNG |
| `pictures.floating` | partial | partial | partial | partial | partial | partial | — | explicit offsets and basic body square, top/bottom and overlay modes; other anchors display inline and retain the source package |
| `sections` | yes | yes | yes | yes | yes | partial | — | size, orientation, four margins, equal columns, next-page and continuous starts, page number start and format, header and footer distances; generated sections measured; balanced columns not kept, odd- and even-page starts begin the next page |
| `headers-footers` | partial | partial | partial | partial | partial | partial | — | per section with default, even and first kinds; formatted paragraphs, PNG pictures and PAGE/NUMPAGES; tables with their formatting, up to 8 deep (more than 10 columns become lines of text); VML watermarks and other fields' updating are not kept; edited on the page with formatting, pictures, tables and page numbers, without lists or links; generated and edited headers measured |
| `notes` | partial | partial | yes | yes | partial | ? | — | plain text only |
| `comments` | partial | partial | partial | yes | partial | ? | — | plain text; no replies |
| `revisions.text` | yes | yes | yes | yes | yes | ? | — |  |
| `revisions.formatting` | partial | partial | yes | partial | partial | partial | — | text and paragraph formatting; table, section and paragraph-mark revisions are omitted with a warning |
| `hyperlinks-bookmarks` | yes | yes | yes | yes | yes | ? | — |  |
| `fields` | yes | partial | partial | partial | yes | ? | — | anchored ranges with their result text; TOC can be rebuilt; other fields not updated |
| `equations` | partial | partial | partial | partial | partial | partial | — | fractions, scripts, roots, brackets, n-ary operators and matrices, edited as Word's linear form; accents, bars, group characters, boxes and pre-scripts simplified with a warning; Word read back a Word-made fixture after export |
| `content-controls` | partial | partial | partial | partial | partial | partial | — | rich text, plain text, check box, drop-down list, combo box and date controls with locks and placeholders; other kinds kept; protection modes and everyone regions enforced; Word read back a Word-made form after export and after filling it in; legacy form fields and data binding not handled |
| `drawings-textboxes` | — | — | — | — | — | — | — |  |
| `charts-smartart` | — | — | — | — | — | — | — |  |
| `package.preserved-parts` | yes | partial | — | — | yes | ? | — | supported package parts kept byte for byte; Track Changes settings may be rewritten |
| `package.unsupported-content` | partial | partial | — | — | partial | ? | — | detected opaque content, including table and paragraph-mark revisions, retains its original package for unchanged DOCX export and a narrowly verified text edit; Word reopened both versions of one content-control fixture |
| `render.pdf-page-size` | yes | yes | partial | yes | yes | partial | — | Wordforge's PDF MediaBox is whole points (595 x 842 for A4; Word 595.32 x 841.92); layout uses the exact size |
<!-- docx-matrix:end -->
