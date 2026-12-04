#pragma once
#include "core/layout/layout.hpp"
#include <include/core/SkCanvas.h>
#include <include/core/SkPicture.h>
#include <memory>
namespace wf {
// The version of the Skia build this was compiled with (pkg-config's, such as
// "143.r77119.da51f0d6").
const char *skiaVersion();
// Keeps a recorded picture of each page of the latest synchronized layout, up to about
// `pictureBudget` bytes of pictures; beyond it pages are recorded when first drawn and
// the least recently drawn pictures are dropped (and recorded again when needed).
inline constexpr std::size_t defaultPictureBudget = std::size_t{128} << 20;
class PageRenderer {
  public:
    explicit PageRenderer(std::size_t pictureBudget = defaultPictureBudget);
    ~PageRenderer();
    // Returns the number of pages recorded. With `record` false, new and changed pages are
    // left to be recorded when first drawn (as when a long document is paginated in slices
    // and most new pages are never shown).
    std::size_t synchronize(const Layout &, bool record = true);
    // Draws a recorded page; throws std::logic_error for one beyond the budget.
    void drawPage(SkCanvas &, std::size_t page) const;
    // Draws a page, recording it first if needed. `layout` must be the one last
    // synchronized; a page that needs recording must have no released lines (throws
    // std::logic_error; see LayoutEngine::restore).
    void drawPage(SkCanvas &, const Layout &, std::size_t page) const;
    // Approximate bytes of the pictures kept.
    std::size_t pictureBytes() const;
    void drawSelection(SkCanvas &, const Layout &, Selection, std::size_t page,
                       std::uint32_t color = 0x66805a3b) const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace wf
