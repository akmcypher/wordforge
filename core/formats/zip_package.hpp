#pragma once
#include <cstddef>
#include <map>
#include <string>
namespace wf::opc {
using Parts = std::map<std::string, std::string>;
// What a package may hold. By default it is at most 16 MiB as stored and 64 MiB expanded;
// one part may use the whole expanded limit.
struct Limits {
    std::size_t stored = 16 * 1024 * 1024, expanded = 64 * 1024 * 1024;
};
Parts read(const std::string &, Limits = {});
std::string write(const Parts &, Limits = {});
} // namespace wf::opc
