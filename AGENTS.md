# Wordforge agent entry point

Read in order: `AGENT_HANDOFF.md`, `CURRENT_STATUS.md`, `ENGINEERING_ROADMAP.md`,
`COMPATIBILITY_MATRIX.md`, then `docs/ENGINEERING_DIRECTIVE.md` for the full scope.
This is the public repository (https://github.com/akmcypher/wordforge, Apache-2.0).
It was exported from the private Meridian repository on 2026-11-13; that copy is
frozen. Development happens here only.

- Work on a branch and open a pull request into `main`; CI runs on every PR.
  Never rewrite published history or add `Co-authored-by` trailers. Preserve
  uncommitted work; inspect status/diffs first.
- This repository is public: commit only with the GitHub no-reply address, never
  personal emails, machine-specific secrets or private paths beyond build notes.
  Never attach a self-hosted runner (pull requests from forks would run on it).
- Keep C++20, Qt6 Widgets, Skia m143, HarfBuzz, FreeType and ICU. Core model and
  formats must not depend on widgets; layout must not depend on the UI.
- The phase ledger distinguishes implemented, partial, planned and unverified.
  Do not treat a plan, a test count, or a packed Snap as production readiness.
- Finish a buildable vertical increment, verify it, update status/handoff and
  publish focused commits. Do not leave empty feature shells or duplicate models.
- Never close a user's running editor to unlock a build. Use a new build directory.
- Imports must preserve the active document on failure. Partial DOCX imports
  require a warning/consent and open as copies. A package-part registry
  (`PreservedPackage`) keeps document properties, theme, settings, font table, web
  settings and custom XML byte for byte (only the Track Changes switch in settings is
  rewritten); footnotes, endnotes and comments are imported as plain text, hyperlinks with their
  targets, Word theme colours and built-in heading styles as Word defines them, fields (TOC,
  PAGEREF, PAGE...) as anchored ranges with their result text, and tracked text
  insertions/deletions and text/paragraph formatting changes as tracked changes, content controls (with their Word properties),
  editable regions and document protection as editable model state; other unknown content inside the document body
  (table/section/paragraph-mark revisions, unknown elements) is still omitted with a warning;
  sections keep size, orientation, all four margins and equal columns. Do
  not describe this as full DOCX preservation.
- Test both actual Windows and Ubuntu paths where available. Offscreen tests
  alone do not prove desktop accessibility, installed packaging or Word fidelity.
- The user prefers autonomous phased implementation; routine engineering choices
  do not require repeated approval. Public product releases remain a separate task.
