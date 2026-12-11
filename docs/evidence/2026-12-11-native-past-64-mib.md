# Native documents past 64 MiB of XML (0.6.26)

## Finding

Since 0.6.24, native documents over 16 MiB of XML have been saved as ZIP packages. Every
package shared one limit of 64 MiB expanded. Documents of more than about 11,000 pages of
short paragraphs therefore could not be saved as `.wfg` or recovered. At 15,000 pages the
recovery snapshot reported "OPC content exceeds supported limits", and so did saving.
Their packages are only about 1.3 MiB.

## Change

- **`opc::Limits`** (`core/formats/zip_package.hpp`): the ZIP reader and writer take the
  limits a package may use. The defaults are unchanged: 16 MiB stored and 64 MiB
  expanded, with one part allowed to use the whole expanded limit. DOCX and ODT use the
  defaults.
- **Native packages** (`core/formats/native.cpp`): the stored limit stays 16 MiB, but the
  XML may expand to 256 MiB, about 44,000 pages of short paragraphs. A larger document
  is still refused, however well it compresses.
- **Unchanged:**
  - the file limit and the plain-XML limit (16 MiB);
  - the version and transport rules, so a long document is still WFG2;
  - WFG1–25 output.
- **Compatibility:** 0.6.25 and earlier refuse these files, which they could not save
  either.

## Tests

- **`NativeLongDocuments.PastSixtyFourMiBAreSavedAndOpenAgain`:** 70,000 paragraphs of
  about 1,000 characters make over 64 MiB of XML.
  - They save as a WFG2 package under 16 MiB and reopen with every paragraph equal.
  - The DOCX reader still refuses that package.
- **`NativeLongDocuments.LimitsStillHold`:** packages under 1 MiB are refused when they
  expand past their limit:
  - for a ZIP package, past 64 MiB;
  - for a native document, past 256 MiB.
  - The 65 MiB one now opens as a native document.
- **Mutation checks:**
  - Reading native packages with the default limits fails both tests.
  - Raising the native bound to 1 GiB fails the limits test.

All seven CTest suites pass on Windows ARM64. The 114 corpus documents open without
warnings.

## Measurements

Windows ARM64 Release, offscreen, `wordforge_desktop_benchmark`, 450,000 short paragraphs
(15,000 pages, about 85 MiB of XML), three runs.

| Operation | Before (0.6.25 code) | After | Longest interface pass |
| --- | --- | --- | --- |
| Recovery snapshot (`--recovery`) | refused: "OPC content exceeds supported limits" | saved in 4.6–5.9 s on its worker | 3.3–61 ms |
| Save as `.wfg` (`--save`) | refused, same error | 1.29 MiB, saved in 4.5–4.6 s on the worker | 31–48 ms |
| Open the `.wfg` (`--open`) | not possible | shown after 2.99–3.02 s | 47–60 ms |

## Still not done

- **Over 256 MiB:** a native document over 256 MiB of XML is still refused.
- **Memory:** a document of that size needs about 2 GB of memory at 0.6.25's figure of
  44 KiB per page.
- **Snapshots:** a snapshot at 15,000 pages takes about 5 s on its worker; snapshots due
  meanwhile are skipped.
