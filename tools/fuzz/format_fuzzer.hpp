#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace wf::fuzz {
// Number of adapter selectors (the first byte of an input, modulo this).
std::size_t selectors();
// The HTML reader (Qt's) needs a QGuiApplication for font-relative CSS units (em, ex)
// and aborts without one, so inputs are parsed as in the application: with an offscreen
// QGuiApplication, created on first use when there is none.
void ensureGuiApplication();
// Parses one input; aborts with a message on a failure (see format_fuzzer.cpp).
void consume(const std::uint8_t *data, std::size_t size);
// An input that gives `file` to the adapter `selector`.
std::string seedInput(std::size_t selector, const std::string &file);
// Valid inputs for every adapter, written by the format writers from one sample document
// (with a table, a footnote, a comment, a bookmark, a link, a list and a section break),
// the Word-saved DOC fixtures (when built with WORDFORGE_FIXTURES), plus a CSV file.
std::vector<std::string> seeds();
} // namespace wf::fuzz
