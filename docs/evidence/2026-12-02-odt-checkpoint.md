# ODT/OTT checkpoint, 2026-12-02

Continued the interrupted adapter on `codex/word-fidelity-0622` from 53c864b.
The desktop and fidelity CLI use the same format dispatcher. ODT supports
editable paragraphs, headings, basic character and paragraph properties,
whitespace and web/mail links. OTT imports as a new document copy. The File
menu offers New from template for DOTX and OTT.

Imports report omitted structures before opening a copy. Exports refuse
unsupported model content before the atomic desktop save. MIME declarations,
namespaces, ZIP paths, encryption and package/XML/style/text limits are checked.
No native format or dependency change is introduced.

## Verification

- Fresh Windows ARM64 Release build: `cmake --build build/continue-0622 --parallel 3`.
- Nine ODT unit tests passed. Two added regressions failed before the underline
  fixes and passed afterwards. They cover inherited disabled underline,
  double-to-single overrides, and disabling inherited double underline.
- Desktop `alternateDocumentFormatsOpenEditSaveAndReopen`: passed for RTF,
  Markdown and ODT (3 QtTest entries including setup/cleanup).
- Original DOCX corpus: 114 conversions, zero errors, warnings or layout errors.
- Existing Word-generated multilingual ODT: converted to DOCX with 92 paragraphs
  and eight distinct warnings. Lists, tables, extra package parts and unsupported
  formatting/page definitions remain omitted. This does not certify fidelity.
- Final full CTest rerun passed document, layout, formats, rendering and self-test
  (5/6 suites). Desktop recovery/theme persistence failed under sandbox restrictions;
  its earlier explicit log recorded 64 passes and two failures. The focused document
  adapter desktop workflow passed. The self-test passed after app-data access was
  granted. No full six-suite pass is claimed.
- Fresh Word COM creation failed with E_ACCESSDENIED; WSL returned
  Wsl/E_ACCESSDENIED. No new Word or Ubuntu pass is claimed.

The underline handling follows the [ODF 1.3 schema specification](https://docs.oasis-open.org/office/OpenDocument/v1.3/os/part3-schema/OpenDocument-v1.3-os-part3-schema.html):
type/width overrides do not themselves turn an inherited disabled line on.

The complete 22-target release remains unfinished. This checkpoint is for PR
review; it does not assert a published 0.6.22 release.
