# Byte bounds for the spelling and picture caches (0.6.24)

## Finding

Two caches were bounded only by the document, not by a byte budget:
- **Spelling (`PageView`):** it kept the misspelled ranges of every paragraph ever shown,
  for as long as the window lived. Scrolling through a long document checked and kept all
  of its paragraphs. Entries for deleted paragraphs were never dropped.
- **Pictures (`PageRenderer`):** for every picture drawn, it held a copy of the picture's
  PNG bytes for the codec, on top of the document's own copy. With 48 MiB of distinct
  pictures, the renderer took 82–87 MiB. Decoded pixels themselves go to Skia's resource
  cache, which has its own limit (32 MiB by default).

## Change

- **Spelling:** misspellings are kept up to `defaultSpellingBudget` (4 MiB, approximate
  bytes including the hash node).
  - Beyond it, the least recently shown paragraphs are dropped in batches, down to three
    quarters of the budget. The paragraph being shown is never dropped.
  - A dropped paragraph is checked again when it is shown again.
- **Pictures:** the codec now reads the document's own PNG bytes, kept alive by a reference
  to the image resource, instead of a copy. Decoding is unchanged. The decoded pixels stay
  in Skia's bounded resource cache.

## Tests

- **`DesktopTest::spellingResultsStayWithinTheirByteBudget`:** 2,000 paragraphs with a
  16 KiB budget.
  - Checking every paragraph keeps the cache within the budget, and the results stay
    correct.
  - A dropped paragraph is checked again correctly.
  - With the default budget, the same pass keeps more than four times as much.
  - Mutation check: without trimming, the test fails.
- **`Rendering.DecodedPicturesStayWithinSkiasResourceCache`:** draws more decoded picture
  pixels than Skia's cache limit (9 MB each).
  - Every page shows its own picture.
  - The cache stays within its limit throughout.
  - This test covers the bound on decoded pixels; the removed copy is shown by the
    measurement below.

All seven CTest suites pass on Windows ARM64. The 114 corpus documents open without
warnings.

## Measurements

Windows ARM64 Release. A temporary probe inserted 40 distinct 600×600 noise pictures
(48 MiB of PNG), one per page, recorded and drew every page, and read the renderer's
committed memory. Before is main 6f30bc7's renderer. Three runs each:

| Pictures | PNG data | Renderer before | Renderer after |
| --- | --- | --- | --- |
| 40 | 48.0 MiB | 81.8–86.7 MiB | 31.6–32.0 MiB |

The 32 MiB left is Skia's decoded-pixel cache at its limit. The document's limit of 64
MiB of picture data previously allowed up to another 64 MiB of copies in the renderer.

**Spelling (estimate, not measured):** before this change, an entry for a paragraph
without misspellings was about 80 bytes, counting the hash node and bucket. Showing every
paragraph of a 300,000-paragraph document therefore kept about 23 MiB, and it grew with
every paragraph shown. The cache now keeps at most about 4 MiB.

## Still not done

- **Typeface cache:** the renderer keeps every font face it has loaded. It is bounded by
  the fonts the document uses.
- **Picture recordings:** recorded pages reference their decoded images. They are bounded
  by the picture budget (128 MiB).
- **Document model:** this is now the largest per-page cost: about 1.1 KiB per short
  paragraph.
