# Native version migrations and the Skia matrix (0.6.24)

## Native versions WFG1–25

Each native version already had a round-trip test. Those tests write a document with the
current writer and read it back, so a change in how an old version is read changes both
sides and passes. There was one frozen old file, WFG1's.

- **Frozen files:** `tests/fixtures/native` now holds one frozen file per version, WFG2 to
  WFG25. WFG1 keeps `tests/fixtures/legacy-v1.wfg`. Each file has exactly the feature its
  version added and nothing newer:
  - **2:** plain text
  - **3:** a bookmark
  - **4:** a picture (ZIP transport)
  - **5:** a table
  - **6:** a changed style
  - **7:** a character style
  - **8:** a header
  - **9:** a footnote
  - **10:** a tracked change
  - **11:** justification
  - **12:** a link
  - **13:** a section break
  - **14:** a tab stop
  - **15:** keep with next
  - **16:** widow control
  - **17:** superscript
  - **18:** contextual spacing
  - **19:** even-page headers
  - **20:** a first-page header
  - **21:** unequal margins
  - **22:** table row height
  - **23:** a repeated header row
  - **24:** an equation
  - **25:** read-only protection
- **Writing them:** `NativeMigration.WritesFixtures` wrote these once, and checks each
  came out at exactly its version. It runs only with `WF_WRITE_NATIVE_FIXTURES` set. The
  files are binary in `.gitattributes` and are never regenerated.
- **What they open as:** beside each file, `wfgN.expected.xml` is what it opens as,
  saved in the current format.
- **`NativeMigration.EveryVersionOpensAsItAlwaysHas`** opens all 25. For each, it checks:
  - the document validates;
  - saving gives the expected XML byte for byte;
  - saving keeps the oldest version that holds the document (WFG1 becomes WFG2);
  - opening the saved file and saving again changes nothing.

  An intended change, such as a new writer version, is accepted by running with
  `WF_WRITE_NATIVE_EXPECTED=1` and reviewing the changed files.
- **`NativeMigration.NewerVersionsAreRefused`:** files from a newer version are refused.
- **Mutation check:** WFG1 files were made to allocate paragraph identifiers differently.
  The suite then failed for WFG1 alone.

## Skia

The [Skia matrix](../compat/skia-matrix.md) records the one tested build, m143 at
`da51f0d6`, and how each platform gets it.

- **Configure time:** CMake now refuses any other build. Before, it accepted any 143.x
  build. `WORDFORGE_ALLOW_UNTESTED_SKIA` turns the refusal into a warning.
  `tools/build-linux.sh` now names the commit in its pkg-config version, as MSYS2's
  package does.
- **Verified locally:** a fake `skia.pc` saying only `143` is refused, and accepted with
  a warning when the option is on.
- **Compile time:** the renderer asserts the headers are m143.
- **Rendering test:** `Rendering.BuiltWithTheTestedSkia` checks the version.

Not covered: other milestones are not built or tested. Windows ARM64 uses MSYS2's current
package, which CI will refuse once MSYS2 moves on.

All seven CTest suites pass on Windows ARM64; the 114 corpus documents open without warnings.
