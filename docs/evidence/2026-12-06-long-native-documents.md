# Long documents saved and recovered natively (0.6.24)

## Finding

The native reader refused document XML over 16 MiB, and `serializeNative` checks its own
output by reading it back. A document over 16 MiB of XML could therefore not be saved as
`.wfg`, and its recovery snapshot was refused every 30 s: about 85,000 short paragraphs,
or 2,800 pages. Its XML compresses to under a megabyte. The ZIP reader also refused any
single part over 16 MiB, though the package as a whole may expand to 64 MiB. That
stopped DOCX files with a long `document.xml` (about 25,000 short paragraphs) as well.

## Change

- **Package parts (`zip_package.cpp`):** one part may now use the whole 64 MiB expanded
  limit. The 16 MiB limit on the stored package, the 64 MiB total, the 4,096-entry limit
  and the size and checksum checks are unchanged.
- **Native documents (`native.cpp`):**
  - Document XML may be up to 64 MiB inside a package. Plain (unpackaged) XML is still
    limited to 16 MiB.
  - `serializeNative` packages a document whose XML exceeds 16 MiB, so the file stays
    within the 16 MiB file limit. Smaller documents are written exactly as before: the
    frozen WFG1–25 files and their expected output are unchanged.
- **Version and transport rule:** a document keeps the oldest version that holds it, so a
  long plain document is still WFG2. Before WFG6, versions 2 and 3 had to be plain XML;
  they may now be packaged only when their XML is over 16 MiB, which no earlier writer
  could produce. Every file earlier writers made is checked as before, including a short
  WFG2 document put in a package, which is still refused.
- **Compatibility:** 0.6.23 refuses these long files (part over 16 MiB). It could not
  save them in the first place.

## Tests

- **`NativeLongDocuments.AreSavedPackagedAndOpenAgain`:** a 90,000-paragraph document has
  over 16 MiB of XML.
  - It saves as a package under 16 MiB.
  - It stays WFG2.
  - It reopens with every paragraph equal.
  - The same XML stored plainly is refused.
- **`NativeLongDocuments.LimitsStillHold`:**
  - A hand-made package whose XML expands past 64 MiB (under 1 MiB stored) is refused by
    the native and ZIP readers, and the ZIP writer refuses that XML.
  - A short WFG2 document in a package is refused.
- **`DesktopTest::longDocumentsAreSavedAndRecoveredNatively`:** an edited
  90,000-paragraph document gets a recovery snapshot. It is saved as `.wfg` under 16 MiB
  and reopens with the edit.
- **Unchanged:** the native migration suite (WFG1–25) passes unchanged.

All seven CTest suites pass on Windows ARM64. The 114 corpus documents open without
warnings.

## Measurements

Windows ARM64 Release, offscreen, three runs each.

**`wordforge_desktop_benchmark --recovery N`:** the handler, the longest pass until the
snapshot's result is shown, and the time until it is shown.

| Pages | Before (main ad41792) | After: handler | Longest pass | Snapshot shown after |
| --- | --- | --- | --- | --- |
| 1,067 | saved | 0.07–0.11 ms | 5.2–8.7 ms | 256–328 ms |
| 5,334 | refused, over 16 MiB | 0.07–0.10 ms | 22.5–28.8 ms | 1,557–1,910 ms |
| 10,000 | refused, over 16 MiB | 0.07–0.12 ms | 34–87 ms | 4,782–5,323 ms |

**`wordforge_desktop_benchmark --open N format`:** each of these files was refused before.

| File | Stored | Shown after | Longest pass |
| --- | --- | --- | --- |
| DOCX, 32,000 paragraphs | 0.08 MiB | 846–1,122 ms | 21.5–98.2 ms |
| DOCX, 48,000 paragraphs | 0.12 MiB | 1,282–2,011 ms | 28.8–36.8 ms |
| Native, 300,000 paragraphs (10,000 pages) | 0.86 MiB | 1,776–2,437 ms | 107–122 ms |

## Still not done

- **Hand-back pause:** opening 10,000 pages still pauses for about 110 ms when the
  document is handed back. That is first-screen preparation, which is linear in the
  document.
- **Snapshot time:** a snapshot at 10,000 pages takes about 5 s on its worker:
  serializing, compressing and reading back. Snapshots due meanwhile are skipped.
- **The 64 MiB bound:** a document over 64 MiB of XML (about 11,000 pages of short
  paragraphs, fewer with more formatting) still cannot be saved natively or recovered.
