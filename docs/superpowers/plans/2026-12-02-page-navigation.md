# Page navigation implementation plan

> **For agentic workers:** Use executing-plans to implement this increment inline.

**Goal:** Start 0.6.23 with a working Go to page command from the remaining navigation target.

**Architecture:** Reuse PageView's current layout and page offsets to scroll to a
one-based page number. Preserve the document, caret, selection and undo history.
Expose the command in Edit and the command palette with Ctrl+G.

**Tech stack:** Existing C++20/Qt6 desktop. No dependency or native schema change.

**Spec:** Target 17 in `docs/compat/0.6.22.md`; owner requested pushing the current
0.6.22 checkpoint and starting 0.6.23 without further approval questions.

## Design and constraints

Page navigation moves the viewport, keeping an active selection available for
editing. Choosing a page through a spin box avoids accepting invalid textual
numbers. PageView rejects zero and values beyond its current page count.
Reuse retained pagination rather than creating a second page index or relayout.
Heading trees and thumbnails remain follow-up navigation work.

## Steps

- [x] Add a failing desktop test that finds Go to page, enters page 3 and confirms
  navigation without document or selection changes.
- [x] Add `bool PageView::goToPage(std::size_t)` and the Edit/Ctrl+G command.
  Scroll to the retained page offset, reject out-of-range values unchanged.
- [x] Verify first/last page, range failures and selection preservation.
- [x] Build, run focused desktop tests, review the diff and record full-suite limits.
- [x] Commit the first 0.6.23 increment with the repository identity.

## Carry-forward ruling

0.6.22 is a checkpoint, not a completed 22-target certification. All unfinished
targets remain visible in its ledger. No release tag, promotion or full
compatibility claim follows merely from starting this branch.
