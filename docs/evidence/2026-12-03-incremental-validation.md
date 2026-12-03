# Incremental validation and edit memory (2026-12-03)

Windows 11 ARM64 (Snapdragon X X126100, 16 GB), Release, clang from MSYS2 clangarm64.
Before is PR #88 head 1676efe; after is the change that introduced this record. Each row
is one run of the stated benchmark; the typing figures are distributions over the
listed number of keystrokes in that run.

## What changed

- `ParagraphList` keeps paragraphs in shared chunks of 256. Copying a list (every undo
  snapshot does) and then changing it copies one chunk and the chunk table, not one
  pointer per paragraph. Shared prefixes and suffixes are found chunk by chunk.
- Typing resolves only the anchors (bookmarks, comments, fields) in the edited
  paragraphs. Anchors are stored by paragraph identity, so others never move.
- `validateDocument(document, &validated)` checks the paragraphs between the shared
  prefix and suffix. It looks at shared paragraphs again only when the change could
  affect them: a removed list, picture, revision or footnote they could refer to, an
  identifier below the old allocator that the old document did not use elsewhere, table
  membership, or anchors in changed paragraphs. Comment, bookmark and field positions are
  resolved through one position table instead of one document scan per anchor.
- Pagination keeps a pointer to each paragraph with its retained inputs, so it does not
  index the chunked list.

## Model transactions

`wordforge_transaction_benchmark --typing <paragraphs> <keystrokes> <anchors>` types one
character per edit in the middle of the document; each anchor count adds that many
comments, bookmarks and fields. `validate` is `validateDocument(after, &before)` for
the same edit, the call every transaction makes.

| Paragraphs | Anchors ×3 | Keystrokes | Edit P50 / P95 / P99 ms before | After | Validate P50 / P95 / P99 ms before | After | Peak MiB before | After |
|---:|---:|---:|---|---|---|---|---:|---:|
| 34,000 | 0 | 300 | 0.617 / 1.014 / 2.066 | 0.037 / 0.050 / 0.168 | 1.693 / 2.092 / 2.402 | 0.005 / 0.006 / 0.016 | 205 | 52 |
| 34,000 | 100 | 300 | 4.174 / 5.864 / 6.405 | 0.046 / 0.072 / 0.136 | 14.243 / 16.734 / 18.829 | 0.036 / 0.044 / 0.090 | 215 | 62 |
| 340,000 | 0 | 200 | 6.083 / 7.489 / 8.538 | 0.067 / 0.086 / 0.369 | 22.579 / 23.905 / 24.711 | 0.014 / 0.018 / 0.027 | 1,430 | 429 |
| 340,000 | 100 | 200 | 55.224 / 60.265 / 63.658 | 0.082 / 0.110 / 0.197 | 393.604 / 406.926 / 422.181 | 0.052 / 0.060 / 0.075 | 1,462 | 436 |

The benchmark keeps the document before every keystroke alive, as undo history does, so
peak memory mostly measures what each snapshot copies. The model-only grouped page break
at 34,000 paragraphs took 3.94 ms before and 0.12 ms after.

## End-to-end checks

`wordforge_benchmark 1000` (36,000 paragraphs, 1,000 pages), alternating builds, two or
three runs each:

| Measure | Before | After |
|---|---|---|
| Initial layout ms | 3,034–3,202 | 3,054–3,186 |
| Incremental edit layout ms | 3.58–4.21 | 4.20–5.15 |
| Native save ms (serialize, parse back, validate twice) | 245–266 | 258–279 |
| Peak MiB | 820–821 | 822–823 |

`wordforge_desktop_benchmark --long 38000 100` (1,267 pages): keystroke P50 6.65–6.87 ms
before, 6.77–7.79 ms after; P95 12.05–12.20 before, 11.59–13.08 after.

Incremental layout is about 0.5 ms slower at this size. Each composition still makes
O(paragraphs) passes over retained inputs (keys, spacing and checkpoints), and a
chunked lookup costs about 9.5 ns against 5.7 ns before (a range loop costs 6.6 ns
against 5.1 ns). Those passes are part of the pagination workstream.

## Verification

- `SharedParagraphs.ChunkedListMatchesAVectorModel`: 3,000 random block inserts, range
  erases, edits, appends and removals against a vector, with copies checked unchanged
  and `sharedSpan` compared with a paragraph-by-paragraph scan after every step.
- `SharedParagraphs.IncrementalValidationAgreesWithAFullCheck`: 15 changes to an
  annotated document (comments, bookmark, footnote, table, tracked change, field),
  10 of them invalid, each checked with and without the validated document.
- All six CTest suites passed. All 114 corpus DOCX files round-tripped with no warnings.
