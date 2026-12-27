# Ubuntu Snap preview

Wordforge is a developer preview, not a stable replacement for Microsoft Word.
The snap `wordforge` is published on the Snap Store (`latest/stable` since
2026-11-13; 0.6.5 since 2026-11-16; see Publication record): `sudo snap install wordforge`.

## Build

Use native Ubuntu 24.04 on the target architecture (amd64 or arm64). First
follow UBUNTU.md to build Skia and Wordforge and run the tests. Additionally:

```sh
sudo apt-get install snapd squashfs-tools qt6-wayland xkb-data libx11-data hunspell-en-us
python3 tools/package-snap.py \
  --build-dir "$HOME/wordforge-build" \
  --skia-dir "$HOME/.local/share/wordforge-deps/skia" \
  --output-dir out/packages
```

The script uses `snap pack`, not remote builds. It bundles the native Qt
runtime/plugins, shared-library closure, DejaVu/Noto fonts, XKB/Compose data
and dependency copyright notices, and writes a package inventory, executable
hash and source-state record inside the payload. It validates the metadata
before packing. Outputs include a `.snap`, SHA256 sidecar and retained staging
directory. Each run uses a new stage; the same version's output file is replaced.
Run it from a clean checkout after building that checkout for release evidence.

The metadata is in `packaging/snap/snap.yaml.in`: core24, strict confinement,
stable grade (since 0.6.1; the version still says preview), no network access. It declares desktop/X11/Wayland/home/cups and
optional removable-media access. The latter may require an explicit connection.
The desktop interface provides the host fonts at /usr/share/fonts; bundled
fallback fonts and the en_US dictionary are read from $SNAP.

## Required installation checks

On a standalone Ubuntu desktop with full Snap confinement:

```sh
sha256sum --check wordforge_0.6.0-preview_amd64.snap.sha256
sudo snap install --dangerous ./wordforge_0.6.0-preview_amd64.snap
snap debug confinement
snap connections wordforge
snap run wordforge --version
snap run wordforge --sample
```

Use `arm64` filenames on ARM64. Test X11 and Wayland independently, keyboard
navigation, international/dead-key composition, clipboard, file dialogs,
formatted save/reopen, PDF export, recovery after killing an edited process,
and refresh/revert preserving drafts. If removable media is needed, connect
`wordforge:removable-media` and test it explicitly. Do not use devmode to claim
that strict confinement passed.

## Executed evidence and limits

* 2026-11-13: tried to get strict confinement in WSL. With `.wslconfig`
  `kernelCommandLine = apparmor=1 security=apparmor` and securityfs mounted,
  AppArmor runs (105 profiles), but snapd still reports `partial`: "apparmor is
  enabled but some kernel features are missing: network". The WSL kernel
  (6.18.58.1-microsoft-standard-WSL2) lacks Ubuntu's AppArmor network mediation,
  and `snap debug sandbox-features` lists only `classic devmode` confinement
  options. **Strict confinement cannot be validated in WSL**; use a real Ubuntu
  kernel (VM, live USB or installed desktop).
* 2026-11-13 (later): repacked with Qt's CUPS print plugin, libhunspell and the
  hunspell-en-us dictionary (64.6 MB). It installs and `--version` runs. The new
  `cups` plug stayed unconnected on WSL, which has no CUPS; printing and spell
  check inside the installed Snap still need testing on a real Ubuntu desktop.
* 2026-11-13: packed the 0.6.0-preview arm64 Snap (64 MB) from 560b931 plus the
  release-prep changes on native Ubuntu 24.04 ARM64 under WSL2. `snap install
  --dangerous` succeeded (core24 rev 2308 downloaded from the Store), all plugs
  except removable-media auto-connected, `snap run wordforge --version` printed
  0.6.0 and `--sample` ran offscreen for 15 s without error. Confinement on WSL is
  `partial` (no AppArmor), so **strict confinement is still unvalidated**, and no
  amd64 Snap has been built.
* Built the 0.3.1 arm64 Snap on native Ubuntu 24.04.5 ARM64 under WSL2. Metadata
  validation and SquashFS packing pass. The unpacked bundle launches through
  its own wrapper and captures a native X11/WSLg sample window.
  The source recipe now targets 0.4; no newly packed/installed 0.4 artifact is claimed.
* All five CTest suites pass on Windows ARM64 and Ubuntu ARM64. A child-process
  regression kills a real process owning a recovery lock, then reads its draft.
* Installed snapd and enabled systemd only in the dedicated WordforgeUbuntu
  distro. `snap debug confinement` reports `partial`; AppArmor is unavailable.
* `snap install core24` fails with `unable to contact snap store`. Both Windows
  and Ubuntu HTTPS requests to api.snapcraft.io time out; DNS resolves. Therefore
  an installed Snap and strict confinement have **not** been validated here.
* The Ubuntu amd64 CI job now packages and uploads a build artifact after tests.
  It has not run remotely; no amd64 success is claimed.

The unsigned local package is useful for further installation testing. It is
not proof of Store acceptance or production readiness. Full DOCX/ODT interoperability,
tables/images, broader desktop testing and recovery across upgrades remain open.

## Publication record

* 2026-12-28 IST: stable updated to 0.6.32-preview, amd64 revision 210 / ARM64 209,
  source 008e473b4272ea2a4c5b2e3c5d37ff8eebbffe7f (tag v0.6.32). Edge run 52164986602
  passed strict-confinement checks. Promotion run 52167088696 verified both archives
  before release and the public stable pointers afterward.
* 2026-12-28 IST: stable updated to 0.6.31-preview, amd64 revision 205 / ARM64 206,
  source d422ceb8927452066f255116e636cf3c897cce50 (tag v0.6.31). Edge run 52153759186
  passed strict-confinement checks; its ARM64 upload needed a second attempt. Promotion
  run 52155850763 verified both archives before release and the public stable pointers
  afterward.
* 2026-12-27 IST: stable updated to 0.6.30-preview, amd64 revision 203 / ARM64 204,
  source 0aa095d2ab90dcb060ea666f919f8d2f48bee175 (tag v0.6.30). Edge run 52020730288
  passed strict-confinement checks. Promotion run 52147255917 verified both archives
  before release and the public stable pointers afterward.
* 2026-12-27 IST: stable updated to 0.6.29-preview, amd64 revision 200 / ARM64 199,
  source 1d0e1131bde51df7f7ea902508e8a712ceefa574 (tag v0.6.29). Edge run 52010662209
  passed strict-confinement checks. Promotion run 52012983181 verified both archives
  before release and the public stable pointers afterward.
* 2026-12-27 IST: stable updated to 0.6.28-preview, amd64 revision 197 / ARM64 196,
  source 4264d78583c3ebea0c94eabe8551e5789ed6f495 (tag v0.6.28). Edge run 52002201343
  passed strict-confinement checks. Promotion run 52004910171 verified both archives
  before release and the public stable pointers afterward.
* 2026-12-27 IST: stable updated to 0.6.27-preview, amd64 revision 190 / ARM64 191,
  source 8244bfc232f5c77e16828407253d54ed81946c9d (tag v0.6.27). Edge run 51991570649
  passed strict-confinement checks. Promotion run 51994271444 verified both archives
  before release and the public stable pointers afterward.
* 2026-11-29 IST: stable updated to 0.6.16-preview, amd64 revision 107 / ARM64 106,
  source e122fba1623f8c1b31c1c682ca6d2361cf3dafcb (tag v0.6.16). Edge run 46254102088
  passed strict-confinement checks. Promotion run 46256256751 verified both archives
  before release and the public stable pointers afterward.
* 2026-11-27 IST: stable updated to 0.6.15-preview, amd64 revision 99 / ARM64 98,
  source a452901d4a400f03c96b678aeb88e82321c6b968 (tag v0.6.15). Edge run 46005561410
  passed strict-confinement checks. Promotion run 46021933095 verified both archives
  before release and the public stable pointers afterward.
* 2026-11-27 IST: stable updated to 0.6.14-preview, amd64 revision 91 / ARM64 90,
  source 38b5d00719102e93d5474cadc96ee4e3fa978cb2 (tag v0.6.14). Edge run 45880396217
  passed strict-confinement checks. Promotion run 45882208032 verified both archives
  before release and the public stable pointers afterward.
* 2026-11-25 IST: stable updated to 0.6.13-preview, amd64 revision 87 / ARM64 86,
  source 0baebd510a5501cf70ce4c937b9e46336a643280 (tag v0.6.13). Edge run 45430038003
  passed strict-confinement checks. Promotion run 45589594999 verified both archives
  before release and the public stable pointers afterward.
* 2026-11-24 IST: Store listing updated through the Store API: title, summary and
  description from `snap.yaml.in` (the live summary had still been the 2026-11-15 one, as
  uploads don't overwrite a listing edited on the dashboard), and three current light-theme
  screenshots (a report with a table, a letter with tracked changes and comments, the
  multilingual sample) replacing the two from 2026-11-13. The icon is unchanged.
* 2026-11-24 IST: stable updated to 0.6.12-preview, amd64 revision 78 / ARM64 77,
  source a13c8d26698bdbc6891a6e62b1ebef542a3ddf32 (tag v0.6.12). Edge run 45259641652
  passed strict-confinement checks. Promotion run 45263092624 verified both archives
  before release and the public stable pointers afterward.
* 2026-11-23 IST: stable updated to 0.6.11-preview, amd64 revision 76 / ARM64 75,
  source df9bb14681e45efc04b1825efe00a494466faf68 (tag v0.6.11). Edge run 45186259390
  passed strict-confinement checks. Promotion run 45199653472 verified both archives
  before release and the public stable pointers afterward. Its first three attempts
  failed downloading the Store archives (TLS EOF while the Store was throttling); the
  fourth passed.
* 2026-11-23 IST: stable updated to 0.6.10-preview, amd64 revision 64 / ARM64 63,
  source 7eedc2b2e78f98beef27fa2b4e2e9ab5e22982b7 (tag v0.6.10). Edge run 45065655776
  passed strict-confinement checks (the amd64 upload was rerun after a Store
  "Connection aborted"). Promotion run 45070162245 verified both archives before
  release and the public stable pointers afterward.
* 2026-11-23 IST: stable updated to 0.6.9-preview, amd64 revision 60 / ARM64 59,
  clean source 53f8fdcefacaa8207438f97286e30ae304dd5266. Run 45058770992 passed
  both installed strict-confinement checks before edge upload. Manual promotion
  run 45060433513 succeeded after verifying both Store archives and repeated
  public stable verification afterward. No version-label or Windows release change.
  Source includes widow/orphan control and superscript/subscript. WFG16/17 files
  require the newer reader.

Manual promotion is now available through `snap-promote.yml` workflow_dispatch on
main, with `source_commit`, `amd64_revision` and `arm64_revision` inputs. Use only
after explicit owner authorization. Both current edge archives, clean source and
architecture, Store SHA3-384 and executable SHA256, and source ancestry on main
must verify before either release. The existing CI publishing secret is used;
stable pointers and archive identity are verified afterward. Only stale-pointer
propagation retries; checksum/source failures stop. Architecture releases are
sequential, not atomic. Inspect both channels after a failure; never infer rollback.

* 2026-11-13: name `wordforge` registered. First upload (revision 1) was rejected
  by the Store: `desktop` is not allowed in a packed snap's `meta/snap.yaml`; the
  launcher now ships as `meta/gui/wordforge.desktop` (d344e7e). Released to
  `latest/edge`: arm64 revision 2 (local build of d344e7e) and amd64 revision 3
  (CI artifact of PR #1's merge ref). Strict confinement on a real Ubuntu desktop
  is still untested.
* 2026-11-13: 0.6.1-preview promoted to `latest/stable`: amd64 revision 5 and
  arm64 revision 4. Before release, both passed the CI strict-confinement test
  (installed snap, `--self-test`, real Ubuntu runner kernel) with zero AppArmor
  denials. That test first caught TCP denials from libcups falling back to
  `localhost:631`; `packaging/snap/wordforge-launch` now sets `CUPS_SERVER` to the
  cups interface socket `/run/cups/cups.sock` (unless already set), so the
  network-free snap never tries TCP (df43f29).
* 2026-11-14: 0.6.2-preview reached `latest/edge` automatically from the release merge;
  stable stayed on 0.6.1.
* 2026-11-15: 0.6.3-preview promoted to `latest/stable` on the user's approval: amd64
  revision 17 and arm64 revision 16 (edge builds of 41ee309, the v0.6.3 tag), both
  having passed the CI strict-confinement self-test. Command (in WSL, with the Store
  login exported as `SNAPCRAFT_STORE_CREDENTIALS`): `snapcraft release wordforge 17
  stable` and `... 16 stable`; `snapcraft status wordforge` confirmed. Store metrics on
  2026-11-14: about 2 real installs (Germany, Russia) plus Store-internal ones.
* 2026-11-16: 0.6.4-preview promoted to `latest/stable` on the user's approval: amd64
  revision 26 and arm64 revision 27 (edge builds of c705aa8, the v0.6.4 tag), both having
  passed the CI strict-confinement self-test.
* 2026-11-16: 0.6.5-preview promoted to `latest/stable` on the user's approval: amd64
  revision 35 and arm64 revision 34 (edge builds of 5ff9309, the v0.6.5 tag), both having
  passed the CI strict-confinement self-test.
* Store listing live at <https://snapcraft.io/wordforge>: title "Wordforge - Word
  Processor", summary, description, icon, two screenshots, categories Productivity
  and Utilities. Snap Store search for "wordforge" ranks it #1 and "word processor"
  #3 (checked 2026-11-13).
* 2026-11-15: Store search ranked Wordforge #3 for "word processor", #7 for "word", #9
  for "docx", but not in the top 100 for "office", "writer" or "document": search uses
  the name, title and summary. Title changed to "Wordforge - Office Word Processor" and
  summary to "Office word processor and document writer - DOCX, PDF, offline and
  private" (snap.yaml.in); the listing updates with the next upload.
* 2026-11-16: Store search ranked Wordforge #1 for "wordforge", #3 "word processor", #5
  "word" and "writer", #6 "docx", #52 "text editor", #91 "office"; not listed for
  "document", "editor" or "rich text". Summary changed to "Office word processor,
  document editor and writer - DOCX, PDF, rich text" and the description now names
  comments, tracked changes, footnotes and headers/footers (snap.yaml.in); the listing
  updates with the next upload.
* Still not done: an interactive strict-confinement session on a real Ubuntu
  desktop (X11 and Wayland, dialogs, printing to a real printer). The CI test is
  headless.

## Automatic edge releases

`.github/workflows/snap-release.yml` builds the amd64 and arm64 snaps on every
push to `main` that changes more than docs, runs the tests, and uploads both to
`latest/edge` with `snapcraft upload --release=edge`. Installed copies pick the
new revision up on snapd's next refresh. The Store login is the repository
secret `SNAPCRAFT_STORE_CREDENTIALS` (from `snapcraft export-login`); without it
the workflow builds but skips the upload. Pull requests that touch the snap
packaging build both snaps and never upload. Promotion to `stable` stays manual.

## Publication gate

After the checks above pass, authenticate to the intended publisher account,
register an available name, synchronize that name in metadata, rebuild and
submit only to the edge channel. Obtain the user's approval of the concrete
artifact and listing before public release.

2026-11-14: the user chose to publish 0.6.1 on `latest/stable` so Wordforge appears
in Snap Store search (only stable releases are listed), accepting that strict
confinement has not yet been tested on a real Ubuntu desktop. Stable revisions are
promoted by hand from edge with `snapcraft release wordforge <revision> stable`
after the edge build is installed and launched.

Canonical references: [snap pack](https://snapcraft.io/docs/reference/commands/pack/),
[register a snap](https://ubuntu.com/docs/snapcraft/latest/how-to/publishing/register-a-snap/),
[network requirements](https://snapcraft.io/docs/reference/administration/network-requirements/).
