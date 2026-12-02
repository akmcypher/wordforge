# Controlled DOCX preservation and Word reopen

Microsoft Word 16.0.20625 on Windows 11 ARM64 build 26300 opened a generated
content-control DOCX and the document saved by Wordforge after changing one
plain text run. Word exported four pages from each file. Both PDFs and their
document facts passed manifest and source checksum verification.

| Check | Result |
| --- | --- |
| Unchanged Wordforge export | Entire DOCX byte-for-byte identical to source |
| Controlled Wordforge edit | Only the main document XML payload changed |
| Word facts for the edited file | First paragraph reflects the edit, second paragraph still reads “Preserved control value.” |

This measures one controlled edit with an unambiguous mapping to source XML.
The supported save path retains opaque package data and relationships. The
exporter rejects ambiguous edits and blocks exact export of packages detected
with macros or disallowed link targets. Word PDF export confirmed reopening
for this case. Automatic detection of Word repair prompts and certification of
arbitrary edits remain open.

All 120 expanded preservation probes exported successfully. In the supported
package registry, the probed theme, settings, font table, web settings,
document properties, and custom XML payloads were byte-identical on all 120.
Eighty full packages were byte-identical, covering the content-control,
custom-XML body, equation, and formatting-revision families. The other
40 fixtures exercised ordinary exports with supported fields, properties,
bookmarks and links.

The first expanded round lost the revision markup in all 20 formatting-revision
fixtures. The read path now flags run-format, paragraph-format, and
paragraph-mark revisions for guarded export. A regression test verifies
exact export for each revision category.
