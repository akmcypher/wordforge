# Smaller paragraphs and runs in memory (0.6.25)

## Finding

The 0.6.24 ledger found that the document model dominated a long document's memory, at
about 1.1 KiB per short paragraph. Measuring the types showed where it went:

- **`Paragraph`:** 728 bytes, of which 520 were an inline `std::optional<SectionBreak>`
  (a whole page style). Almost no paragraph has one.
- **`Run`:** 288 bytes. Its content variant had room for a picture, which held an inline
  `std::optional<FloatingImage>` that almost no run uses.

## Change

- **`HeapOptional<T>`** (`core/document/document.hpp`): an optional kept on the heap. It
  takes one pointer when empty, copies and compares by value, and offers the
  `std::optional` operations the code uses.
- **Where it is used:** `Paragraph::sectionBreak` and `InlineImage::floating`.
- **Sizes:** a `Paragraph` is now 216 bytes and a `Run` 216 bytes with libc++ (Windows),
  and 224 and 248 bytes with libstdc++ (Ubuntu), whose strings are larger.
- **Formats:** file formats, native versions and results are unchanged; only the in-memory
  representation changed.

## Tests

- **`Document.RareParagraphAndPictureMembersAreKeptOffTheValue`:**
  - An absent section break or placement costs one pointer, and both types stay under 256
    bytes with either standard library.
  - Section breaks and floating placements copy as independent values and compare by
    value.
  - `value()` on an empty one throws, as `std::optional`'s does.
- **Mutation checks:** comparing presence only fails the test, and so does keeping the
  section break inline.
- **Unchanged behaviour:** every existing test of section breaks, floating pictures and
  their formats passes unchanged.

All seven CTest suites pass on Windows ARM64. The 114 corpus documents open without
warnings.

## Measurements

Windows ARM64 Release, `wordforge_desktop_benchmark --pdf N`. It reports committed
memory after paginating N short paragraphs, then exports them to PDF. Before is main
36612b9; runs alternated, three each.

| Document | Committed before | Committed after | Peak during export before | Peak after | Export time |
| --- | --- | --- | --- | --- | --- |
| 5,334 pages (160,000 paragraphs) | 389.6–390.7 MiB | 303.6–304.1 MiB | 417.1–417.6 MiB | 324.6–329.6 MiB | unchanged (16.1–16.5 s) |
| 10,000 pages (300,000 paragraphs) | 614.3–615.3 MiB | 452.4–452.7 MiB | 672.3–672.9 MiB | 510.3–511.1 MiB | unchanged (30.4–31.6 s) |

- **10,000 pages:** about 162 MiB less, or 26%.
- **Per paragraph:** about 550 bytes less (512 from the paragraph, the rest from its run).

## Still linear, and not done

- **Memory per page:** memory is still linear in the document, at about 46 KiB per page of
  short paragraphs.
- **Per paragraph:** what remains is the paragraph and its run (about 216 bytes each plus
  text and allocation overhead) and the engine's checkpoint (128 bytes) and inputs (about
  110 bytes). Each line's geometry costs 184 bytes.
