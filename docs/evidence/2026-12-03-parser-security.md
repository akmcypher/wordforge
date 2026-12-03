# Parser security: malformed input, fuzzing, sanitizers and an SBOM (2026-12-03)

Windows 11 ARM64 (Snapdragon X X126100, 16 GB), Release. The sanitizer and libFuzzer job
runs on GitHub's Ubuntu 24.04 runners; the local MSYS2 CLANGARM64 toolchain ships no
sanitizer or libFuzzer runtime.

## What changed

- **Malformed-document regressions** (`tests/unit/malformed_input_test.cpp`, in
  `format_tests`). Each adapter must reject damaged input with a `std::exception` or
  return a document that passes `validateDocument`:
  - every adapter (native, DOCX, DOCM, DOTX, DOTM, plain text, RTF, Markdown, ODT, OTT,
    HTML, MHTML): about 100 truncations and 400 single-byte substitutions of a valid
    file each;
  - DOCX and ODT packages with each part removed, cut in half or emptied;
  - hostile DOCX: 20,000-level nesting, entity expansion, 200,000 unmatched `<`,
    dangling relationships, empty tables, extreme list levels, sizes and section
    geometry, a truncated ZIP header;
  - hostile RTF, HTML, MHTML, Markdown, plain text and native input: deep groups and
    nesting, oversized `\bin`, out-of-range `\u`, bad base64 and quoted-printable, missing
    MIME boundaries, deep quotes and lists, over-long lines and tables, invalid UTF-8,
    unknown native versions. The whole set must finish within 30 s (it takes about 1 s);
  - CSV mail merge: unterminated quotes, duplicate and empty headers, invalid UTF-8,
    100,000 empty columns, data over the 16 MiB limit.
- **Finding fixed: HTML nesting.** Qt's HTML reader takes time quadratic in element
  nesting: 1,000 levels took 0.18 s, 4,000 took 0.41 s, 16,000 took 3.9 s and 100,000
  did not finish in 30 s. HTML and MHTML imports now refuse documents nesting elements
  more than 256 levels deep before Qt reads them. The pre-scan is linear. Elements that
  HTML closes implicitly (`p`, `li`, table cells and so on) or that never close are not
  counted, so pages with unclosed paragraphs and list items still open.
- **Fuzz harness** (`tools/fuzz`). `format_fuzzer.cpp` is one target for every adapter,
  including the Word 97-2003 DOC reader merged from main (seeded from its Word-saved
  fixtures):
  the first byte chooses the adapter. Any outcome other than a `std::exception`
  rejection or a valid document is a failure: a crash, a sanitizer report, another
  exception type, an accepted document that fails `validateDocument`, or a native file
  written from it that does not read back. Seeds come from the format writers (a
  document with styles, a link, a footnote, a comment, a bookmark, a list, a table and
  a section break, reduced for writers that cannot express all of it) plus a CSV file.
  - `wordforge_fuzz` is a standalone driver that replays files and runs a seeded
    mutation loop. It applies byte-level changes and, for DOCX and ODT, changes inside
    a package part and zips it again so the XML readers see damage. On abort or fault it
    writes the input to `fuzz-crash-input`. ctest runs it as `fuzz` with 4,000 fixed-seed
    inputs (under 1 s) on Windows and Ubuntu.
  - With `-DWORDFORGE_LIBFUZZER=ON` (clang, with sanitizers), `wordforge_format_fuzzer` is
    the libFuzzer build of the same target, with coverage instrumentation on the
    libraries.
- **Sanitizer build.** `-DWORDFORGE_SANITIZERS=address,undefined` instruments every
  target (`-fno-sanitize-recover=all`). `-DWORDFORGE_FORMATS_ONLY=ON` builds only the
  model, the formats, their tests and the fuzzers, without Skia, typography, spelling or
  the desktop. The new CI job `formats-sanitizers` builds that with ASan, UBSan and
  libFuzzer, runs the document, format and fuzz tests, then runs libFuzzer for 120 s
  from the writer seeds. Crash inputs are uploaded as an artifact.
- **SBOM.** Configuring writes `wordforge.spdx.json` (SPDX 2.3) into the build
  directory. It lists Wordforge and the libraries it links directly, with the versions
  found at configure time (FreeType's release version comes from its header, not the
  libtool version), declared licenses and download locations. CI uploads the Ubuntu and
  Windows SBOMs as artifacts. Transitive platform libraries and the Hunspell dictionaries
  are not listed; `docs/dependencies-msys2.lock.txt` remains the full Windows inventory.

## Measurements

- `wordforge_fuzz --seconds 300 --seed 1..4`, four processes at once: 1,596,723 to
  1,635,542 inputs each, 6,471,294 in all (about 0.42 of them mutated inside DOCX/ODT
  parts), no failures after the fixes below.
- ctest `fuzz` (4,000 inputs, fixed seed): 0.8 s. `MalformedInput.*`: about 1.5 s.
- Findings, both from the first runs:
  1. HTML nesting (above), first seen as a 30 s timeout on a 100,000-level case.
  2. CSS `em` and `ex` lengths (`margin-right:0Ex`, `text-indent:2em`) abort the process
     when no `QGuiApplication` exists: Qt measures them with the font system. Found by
     seed 1 after about 300,000 inputs, as an uncatchable exit. The desktop application
     always has a `QGuiApplication`, so it is not affected. The harness and the
     malformed-input tests now parse with an offscreen `QGuiApplication`, as the
     application does, and keep the input as a regression. Headless HTML import (a future
     command-line converter) needs one too; see below.
  3. DOC heap corruption (exit status 0xC0000374), found after merging the new Word 97-2003
     reader from main: a table row without its end mark followed by an ordinary paragraph
     left that row's cell lists, which indexed the finished table's paragraphs, to be
     written through when the next table began. One changed byte in the `doc-table.doc`
     fixture triggers it. A libc++ hardened build (`_LIBCPP_HARDENING_MODE_DEBUG`) turned
     it into a bounds-check trap; frame-pointer walking and `llvm-symbolizer` placed it in
     `Reader::build`'s `flushTable`. The reader now keeps such a row's paragraphs after
     the table, in reading order, with a warning
     (`MalformedInput.DocRowWithoutAnEndMarkBeforeABodyParagraphIsKept`). Before, an
     unfinished row at the end of the document was placed before its table and its last
     cell was dropped.
- After the DOC fix, with DOC fixtures among the seeds: 4 × 120 s Release (two seeds were
  the crash above) and 4 × 180 s hardened, 2,606,533 hardened inputs, no failures.
  The Windows CI job now builds the formats with libc++ hardening, runs their tests and
  fuzzes for 60 s with the run's id as the seed.
  `--save-from N` writes each input from mutation N before it is parsed, for failures
  (such as stack overflows) that no handler can catch.

## Not covered

- No sanitizer run on Windows (no runtime in the toolchain); libc++ hardening covers
  container bounds only, not raw pointers or use after free. The desktop, layout and
  rendering code is not built with sanitizers in CI, only the model and formats.
- libFuzzer runs for two minutes per CI run with no corpus kept between runs. Longer
  campaigns (OSS-Fuzz or a scheduled job) and a structure-aware DOCX mutator are not set
  up.
- Dependency vulnerability checks are not automated. The SBOM is the input for them.
- Clipboard HTML (`fragmentFromHtml`) is not given the nesting limit; it reads what the
  user pastes.
- HTML and MHTML import without a `QGuiApplication` abort on font-relative CSS units.
  Any headless tool that imports HTML must create one (offscreen) first.
