// Standalone driver for the format fuzz target where libFuzzer is not available.
//
//   wordforge_fuzz [--seconds N] [--iterations N] [--seed N] [--save-from N] [--write-seeds DIR]
//                  [FILE...]
//
// --iterations (0 for replay only) takes precedence over --seconds (default 10).
// FILEs (raw inputs: selector byte, then the file) are replayed first. Then a seeded
// mutation loop runs over the writer-produced seeds until the time or iteration limit.
// Package formats (DOCX, ODT) are also mutated inside their parts and zipped again, so the
// XML readers see damaged input and not only the ZIP reader. --write-seeds writes the
// seeds as files, for use as a libFuzzer corpus.
#include "tools/fuzz/format_fuzzer.hpp"

#include "core/formats/zip_package.hpp"

#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

namespace {
std::string readFile(const std::filesystem::path &path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

class Mutator {
  public:
    explicit Mutator(std::uint64_t seed) : random_(seed) {}
    std::size_t below(std::size_t limit) {
        return limit ? std::uniform_int_distribution<std::size_t>(0, limit - 1)(random_) : 0;
    }
    // A few byte-level changes, never touching the selector byte at `from` - 1.
    void bytes(std::string &data, std::size_t from) {
        static constexpr const char *tokens[]{"<",  ">",    "&",    "\"", "{\\", "}",   "\\u-1 ",
                                              "\0", "\xff", "\xc3", "]]>", "<!--", "PK\x03\x04",
                                              "\r\n", ",",  "\"\"", "{{",  "}}",  "<w:p>"};
        const auto changes = 1 + below(4);
        for (std::size_t n = 0; n < changes; ++n) {
            const auto size = data.size() - from;
            const auto at = from + below(size + 1);
            switch (below(7)) {
            case 0: // flip a bit
                if (size)
                    data[from + below(size)] ^= static_cast<char>(1u << below(8));
                break;
            case 1: // any byte
                if (size)
                    data[from + below(size)] = static_cast<char>(below(256));
                break;
            case 2: // delete a range
                if (size)
                    data.erase(at == data.size() ? at - 1 : at, 1 + below(16));
                break;
            case 3: { // duplicate a range
                const auto length = std::min<std::size_t>(1 + below(64), data.size() - at);
                data.insert(at, data.substr(at, length));
                break;
            }
            case 4: { // a syntax token
                const auto *token = tokens[below(std::size(tokens))];
                data.insert(at, token, std::max<std::size_t>(1, std::strlen(token)));
                break;
            }
            case 5: // truncate
                data.resize(at);
                break;
            default: // a large run, for limits and repetition
                data.insert(at, 1 + below(4096), static_cast<char>(below(256)));
                break;
            }
        }
    }
    // Mutates one part of a ZIP package and writes the package again.
    bool part(std::string &input) {
        try {
            auto parts = wf::opc::read(input.substr(1));
            if (parts.empty())
                return false;
            auto chosen = parts.begin();
            std::advance(chosen, below(parts.size()));
            bytes(chosen->second, 0);
            input = input.substr(0, 1) + wf::opc::write(parts);
            return true;
        } catch (const std::exception &) {
            return false;
        }
    }

  private:
    std::mt19937_64 random_;
};

// The input being parsed, written to fuzz-crash-input when the process aborts or faults
// so that the failure can be replayed (wordforge_fuzz --iterations 0 fuzz-crash-input).
const std::string *current = nullptr;
extern "C" void saveCurrentInput(int signal) {
    if (current)
        if (auto *file = std::fopen("fuzz-crash-input", "wb")) {
            std::fwrite(current->data(), 1, current->size(), file);
            std::fclose(file);
            std::fputs("input written to fuzz-crash-input\n", stderr);
        }
    std::signal(signal, SIG_DFL);
    std::raise(signal);
}

void run(const std::string &input) {
    current = &input;
    wf::fuzz::consume(reinterpret_cast<const std::uint8_t *>(input.data()), input.size());
    current = nullptr;
}
} // namespace

int main(int argc, char **argv) {
    double seconds = 10;
    std::uint64_t iterations = 0, seed = 1;
    bool counted = false;
    std::uint64_t saveFrom = UINT64_MAX;
    std::vector<std::filesystem::path> replay;
    std::filesystem::path seedDirectory;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        const bool value = i + 1 < argc;
        if (argument == "--seconds" && value)
            seconds = std::stod(argv[++i]);
        else if (argument == "--iterations" && value)
            iterations = std::stoull(argv[++i]), counted = true;
        else if (argument == "--seed" && value)
            seed = std::stoull(argv[++i]);
        else if (argument == "--save-from" && value)
            saveFrom = std::stoull(argv[++i]);
        else if (argument == "--write-seeds" && value)
            seedDirectory = argv[++i];
        else if (argument.starts_with("--")) {
            std::fputs("Usage: wordforge_fuzz [--seconds N] [--iterations N] [--seed N] "
                       "[--save-from N] [--write-seeds DIR] [FILE...]\n",
                       stderr);
            return 2;
        } else
            replay.emplace_back(argument);
    }
    std::signal(SIGABRT, saveCurrentInput);
    std::signal(SIGSEGV, saveCurrentInput);
    std::signal(SIGFPE, saveCurrentInput);
    const auto seeds = wf::fuzz::seeds();
    if (!seedDirectory.empty()) {
        std::filesystem::create_directories(seedDirectory);
        for (std::size_t i = 0; i < seeds.size(); ++i)
            std::ofstream(seedDirectory / ("seed-" + std::to_string(i)), std::ios::binary)
                << seeds[i];
        std::printf("wrote %zu seeds\n", seeds.size());
        return 0;
    }
    for (const auto &path : replay)
        if (std::filesystem::is_directory(path)) {
            for (const auto &entry : std::filesystem::directory_iterator(path))
                if (entry.is_regular_file())
                    run(readFile(entry.path()));
        } else
            run(readFile(path));
    // Every seed must be accepted as it is.
    for (const auto &input : seeds)
        run(input);
    Mutator mutate(seed);
    const auto start = std::chrono::steady_clock::now();
    std::uint64_t count = 0, packaged = 0;
    while (counted ? count < iterations
                      : std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
                                .count() < seconds) {
        auto input = seeds[mutate.below(seeds.size())];
        if (input.size() > 3 && input.compare(1, 2, "PK") == 0 && mutate.below(2) &&
            mutate.part(input))
            ++packaged;
        else
            mutate.bytes(input, 1);
        // Occasionally give the input to another adapter.
        if (!mutate.below(16))
            input[0] = static_cast<char>(mutate.below(wf::fuzz::selectors()));
        // A stack overflow cannot be caught, so --save-from writes each input from that
        // mutation on before parsing it; progress shows where to start.
        if (count >= saveFrom)
            std::ofstream("fuzz-last-input", std::ios::binary) << input;
        if (count % 100000 == 0) {
            std::fprintf(stderr, "mutation %llu\n", static_cast<unsigned long long>(count));
            std::fflush(stderr);
        }
        run(input);
        ++count;
    }
    std::printf("replayed %zu, seeds %zu, mutations %llu (%llu inside packages), seed %llu: "
                "no failures\n",
                replay.size(), seeds.size(), static_cast<unsigned long long>(count),
                static_cast<unsigned long long>(packaged), static_cast<unsigned long long>(seed));
    return 0;
}
