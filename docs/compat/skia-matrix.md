# Skia compatibility matrix

Wordforge is built and tested with one Skia build: milestone m143 at commit
`da51f0d60ea2b14e845a823dc11b405dbeef42d8`. Every platform uses that commit, built in one
of three ways. The rendering suite runs against each.

| Platform | How Skia is built | Version pkg-config reports | Where the tests run |
| --- | --- | --- | --- |
| Ubuntu x64 (CI) | `tools/build-linux.sh` from the commit's source archive (SHA-256 checked) | `143.r77119.da51f0d6` | `ci.yml` ubuntu-x64: all CTest suites |
| Snap amd64 and arm64 | The same script | `143.r77119.da51f0d6` | `snap-release.yml`: all CTest suites before packaging |
| Windows ARM64 (CI, installer, development) | MSYS2's `mingw-w64-clang-aarch64-skia` package `143.r77119.da51f0d6-5` | `143.r77119.da51f0d6` | `ci.yml` windows-arm64 and `windows-release.yml` arm64 |
| Windows x64 installer | `tools/build-skia-msys2.sh`: MSYS2's recipe at a pinned commit, for baseline x86-64 CPUs (package `-5.1`) | `143.r77119.da51f0d6` | `windows-release.yml` x64 |

## What is checked

- **Configure time:** CMake refuses any Skia whose version is not `143.r<n>.da51f0d6`, so
  a newer or different build cannot be picked up unnoticed. One example is MSYS2 moving
  its package on. `-DWORDFORGE_ALLOW_UNTESTED_SKIA=ON` turns the refusal into a warning,
  for trying a new build.
- **Compile time:** `core/rendering/page_renderer.cpp` asserts that the Skia headers are
  m143 (`SK_MILESTONE`).
- **Rendering suite:** `Rendering.BuiltWithTheTestedSkia` reports the build's version. The
  whole rendering suite runs on every row above: page pictures, selection, PDF export
  with links, bookmarks and outlines, and images.

## Not covered

- **Other milestones:** no other Skia milestone is built or tested. Moving to a new one
  means checking the rendering, PDF and font-manager APIs that Wordforge uses, then
  running every row above with it before changing the pinned commit.
- **Windows ARM64 drift:** that row uses whatever MSYS2 package is current when CI runs.
  It is safe only while MSYS2 still ships this commit. If MSYS2 updates, CI fails at
  configure time; the tested build has to be rebuilt (as for x64) or the matrix moved on.
- **Rendering differences:** pixel output is not compared across platforms, because fonts
  differ. The suites compare each platform's output with its own expectations.
