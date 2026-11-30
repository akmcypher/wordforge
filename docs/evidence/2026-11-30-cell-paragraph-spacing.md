# Cell paragraph spacing, 0.6.19 (2026-11-30)

## Cause and change

Cell layout still summed adjacent space after and space before after 0.6.18
corrected body layout. Word overlaps both inside cells too. The cell box now
tracks the preceding visible paragraph's effective after spacing and adds only
the excess before spacing. Row sizing and placement already share this box
measurement. First before and final after remain; covered empty merge paragraphs
do not become predecessors. Contextual suppression applies before overlap.
No model, DOCX or native-format change; WFG21 remains current.

## Word measurements

Microsoft Word 16.0.20625 on Windows 11 10.0.26300 ARM64, locale en-IN.
Two Word-created fixtures contain a 2-by-2 table, each cell containing Alpha,
Bravo and Charlie in Arial 12 pt, single spacing, 12 pt before and either 8 or
20 pt after. Word COM reported first and second paragraph tops 84/109.70 pt
and 84/117.85 pt respectively. This distinguishes overlap from addition.

The existing Word reference generator exported native PDFs, Word facts and
checksummed manifests with the environment/font inventory. References and
reports are local artifacts under `out/slice-0619/`. The same PyMuPDF renderer
compared both PDFs at 150, 200 and 300 DPI without positional normalisation.

| Two-fixture mean | 0.6.18 | This change |
|---|---:|---:|
| Baseline p95, pt | 51.602 | 11.603 |
| Lowest-page SSIM at 150 DPI | 0.9849 | 0.9855 |
| Word page counts | 2/2 | 2/2 |
| Font, line-start and page assignment agreement | 100% | 100% |

Residual categories remain page geometry, horizontal position and vertical
metrics. Hard-coded cell insets, minimum heights and whole-point PDF page boxes
are unchanged. These fixtures are evidence for paragraph-gap behavior, not
complete table fidelity or round-trip certification.

## Permanent regressions

The gap regression failed before the engine fix: measured gaps were 20/32 pt
instead of 12/20 pt. Tests cover both dominant spacing sides, first/final
spacing, independent cells, contextual spacing, row fitting, merged cells and
incremental/fresh composition after edits and undo.

## Verification

The 114-document existing corpus was rendered by both tools and compared against
the same verified Word reference set used for 0.6.18. Geometry was unchanged:
111/114 page counts match Word, median document baseline p95 3.3005 pt, mean
30.0940 pt. No document improved or worsened by more than 0.1 pt. This corpus
does not expose the multi-paragraph-cell case covered by the targeted fixtures.
All 114 documents round-trip with zero warnings. Full-corpus pixel comparison
was not repeated; targeted fixtures were measured at all three DPIs.

All 13 Python framework tests pass, 39 matrix entries validate, and both new
Word reference manifests verify. Independent static review found no actionable
issues in the engine/test diff. The four new cell regression tests pass on
Windows. All six CTest suites passed on Windows ARM64 (126.16 seconds) and
Ubuntu ARM64 through WSL (44.09 seconds), using new build directories.
