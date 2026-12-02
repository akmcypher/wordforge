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
