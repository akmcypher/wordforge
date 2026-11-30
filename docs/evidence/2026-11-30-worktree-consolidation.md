# Wordforge worktree reconciliation, 2026-11-30

## Scope and baseline

This is the public Wordforge native application repository. The private Meridian
export is frozen. A browser data platform, private CI billing recovery and GCP
multi-tenant hosting are not established workstreams in this checkout.

Fetched origin before reconciliation. The baseline is main
`49a2c23efba42e771955b347313d3bf1fc0fca50` (0.6.18), integrated by
[PR #82](https://github.com/akmcypher/wordforge/pull/82).
The clean local main checkout was fast-forwarded from `a749b5e` to that commit.
No remote main update, release, stable promotion or history rewrite was performed.

## Worktrees and preservation

Five registered worktrees were inspected, including tracked and untracked changes:

| Checkout | State at inspection | Disposition |
|---|---|---|
| Main checkout | Clean, two commits behind origin/main | Fast-forwarded to the baseline |
| `wf-base-0615` | Clean detached HEAD at `e122fba` | Retained as a historical comparison checkout |
| `fidelity-baseline-74d649` | Detached at `50819f1`, three modified tracked files and five untracked files | Archived with hashes; left intact as a fidelity experiment |
| `word-fidelity-harness-74d649` | Active `codex/word-fidelity-0619`, dirty cell-spacing work and a running build | Snapshotted; no edits, commits or cleanup performed in this checkout |
| `wordforge-tabs` integration checkout | Clean `codex/final-agent-handoff` at `0573843` | Used to reconcile the existing documentation PR |

Ignored local `out/consolidation/20261130-200451/` in the main checkout contains
ZIP snapshots with original file bytes, tracked binary patches, base commit IDs
and SHA256 manifests. Both ZIPs were reopened and every archived file hash
verified. `pending-history.bundle` preserves both pending local branches and the
fetched main history; `git bundle verify` passed. Active files may have advanced
since this point-in-time backup. Logs and private paths were not added to Git.

The baseline experiment's `core/layout/inspect.cpp`, `inspect.hpp`,
`core/rendering/page_export.cpp`, `page_export.hpp` and
`tools/fidelity/roundtrip.cpp` have exactly the same Git blob IDs as main.
Its other edits wire those components into CMake and desktop PDF export on an
older base. Do not reimport this code as a new implementation. The saved experiment
and `build-base.log` remain available for comparison.

No branches, worktrees, uncommitted files or build directories were deleted.
Removing historical checkouts requires the owner's approval under the handoff.

## Branches and PR reconciliation

At inspection, 71 local branches existed. Only two had commits outside fetched
main: `codex/final-agent-handoff` and `codex/release-0.6.9-handoff`. The latter's
local tip `a675360` is already an ancestor of the former `0573843`; these represent
one unfinished documentation integration rather than two feature implementations.
The remote head of [PR #43](https://github.com/akmcypher/wordforge/pull/43) was
already `0573843`. The other 69 local branch tips were ancestors of fetched main. Of these, 67
were not checked out; their exact names are retained in the ignored local
`branch-inventory.json` for a separately approved cleanup. Branch ancestry alone
does not establish that ignored files are disposable.

Merged fetched main into that existing integration history without rebasing.
Resolved the handoff/status conflicts using current main as the starting point,
then added this audit. Retained the missing 0.6.9 release evidence and Word
structural results. Moved the 2026-11-23 final handoff into `docs/history/` and
marked its channel snapshots, next steps and approval statements historical.
The resulting PR changes documentation only relative to the baseline; all core,
desktop, test, build, packaging and CI files match it exactly.

The live open-PR inventory contained only #43. There is no seven-feature merge
train to reconstruct for Wordforge. Public GitHub-hosted CI on consolidated main
already succeeded in [run 46411627511](https://github.com/akmcypher/wordforge/actions/runs/46411627511).
No evidence supports treating private billing as a blocker for this repository.

## Verification

Fresh Windows ARM64 and Ubuntu ARM64 builds were attempted in new directories,
with no running editor stopped. The Windows build succeeded. A WSL connection
probe failed with `Wsl/Service/WSAETIMEDOUT` while the Ubuntu configure was pending;
no fresh local Ubuntu test result is claimed. Only this task's stuck WSL clients
were stopped; the shared WSL VM and other tasks were left running. Hosted Ubuntu
verification for the exact baseline is the successful run linked above.
The application sources being tested match consolidated main exactly; this is
not a test of the active, uncommitted 0.6.19 cell-spacing changes.

- Windows ARM64: fresh Release build and all six CTest suites passed (169.63 s).
  Local logs: `out/consolidation/windows-build.txt` and `windows-tests.txt` in
  the integration checkout. The layout suite dominated this loaded-machine run;
  it is correctness evidence, not a performance comparison.
- Fidelity framework: all 13 Python tests passed.
- DOCX feature matrix: all 39 entries validated.
- Conflict resolution: no unmerged index entries; staged whitespace check passed.
- Archive ZIP integrity, file hashes and pending Git bundle: verified.

These checks do not certify Word visual parity, installed packaging,
accessibility or macOS compatibility. No new Word corpus run was necessary for
this documentation-only reconciliation.

## Next gate

Publish the reconciled history to the existing PR #43 and check its fresh CI
once. Merge only with green checks and the owner's approval, using the documented
fast-forward push. Only after that merge can the two pending branch histories be
reported as included in main. Retain the active 0.6.19 checkout and preserve
historical worktrees until deletion is explicitly approved.
