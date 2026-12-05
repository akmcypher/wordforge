#pragma once
#include "core/layout/layout.hpp"
#include <string>
namespace wf {
// The composed pages as a PDF, drawn by the same PageRenderer the editor shows. The editor's
// Export PDF and the headless fidelity tool both use this, so a measured PDF is the one users
// get.
std::string renderPdf(const Layout &, const std::string &creator = "Wordforge");
std::string renderPdf(const Layout &, const Document &, const std::string &creator = "Wordforge");
// The same PDF from a layout that `engine` composed from `document` with released lines
// (see ComposeLimit::keep). Each such page is restored just before it is drawn and released
// again after, so the glyphs of only one page are held at a time. Throws
// std::runtime_error if `layout` was not composed from `document`.
std::string renderPdf(LayoutEngine &engine, const Document &document, Layout &layout,
                      const std::string &creator = "Wordforge");
// One page (0-based) as a PNG at `dpi` dots per inch, on white paper.
std::string renderPagePng(const Layout &, std::size_t page, double dpi);
} // namespace wf
