#include "core/document/document.hpp"
#include <algorithm>
#include <iterator>
#include <stdexcept>

namespace wf {
void ParagraphList::countFull(Tree &tree, std::size_t changed) {
    auto full = std::min(tree.full, changed);
    while (full < tree.chunks.size() && tree.chunks[full]->size() == chunkSize)
        ++full;
    tree.full = full;
}
void ParagraphList::splice(std::size_t at, std::size_t count, Chunk added) {
    if (at > size() || count > size() - at)
        throw std::out_of_range("Paragraph range outside the document");
    if (!count && added.empty())
        return;
    auto &tree = ownTree();
    auto &chunks = tree.chunks;
    const auto resized = tree.size - count + added.size();
    if (chunks.empty()) {
        chunks.push_back(std::make_shared<Chunk>());
        tree.starts.push_back(0);
    }
    // Chunks [first, last) hold the replaced paragraphs, or the place of an insertion.
    std::size_t first = at == tree.size ? chunks.size() - 1 : locate(at).first;
    std::size_t last = count ? locate(at + count - 1).first + 1 : first + 1;
    const auto before = chunks[first]->size();
    // A change inside one chunk that stays a reasonable size is made in place.
    if (last == first + 1) {
        const auto after = before - count + added.size();
        // A chunk that shrinks below a quarter is merged with a neighbour instead.
        if (after && after <= 2 * chunkSize &&
            (after >= before || after >= chunkSize / 4 || chunks.size() == 1)) {
            auto *chunk = ownChunk(first);
            const auto offset = static_cast<std::ptrdiff_t>(at - tree.starts[first]);
            chunk->erase(chunk->begin() + offset,
                         chunk->begin() + offset + static_cast<std::ptrdiff_t>(count));
            chunk->insert(chunk->begin() + offset, std::make_move_iterator(added.begin()),
                          std::make_move_iterator(added.end()));
            for (auto k = first + 1; k < chunks.size(); ++k)
                tree.starts[k] = tree.starts[k] - before + after;
            tree.size = resized;
            if (after != before)
                countFull(tree, first);
            return;
        }
    }
    // Otherwise the affected chunks are joined, small leftovers merged with a neighbour,
    // and the result cut again into chunks of at most chunkSize.
    Chunk merged;
    const auto &head = *chunks[first];
    merged.insert(merged.end(), head.begin(),
                  head.begin() + static_cast<std::ptrdiff_t>(at - tree.starts[first]));
    merged.insert(merged.end(), std::make_move_iterator(added.begin()),
                  std::make_move_iterator(added.end()));
    const auto &tail = *chunks[last - 1];
    merged.insert(merged.end(),
                  tail.begin() + static_cast<std::ptrdiff_t>(at + count - tree.starts[last - 1]),
                  tail.end());
    if (merged.size() < chunkSize / 2 && last < chunks.size()) {
        merged.insert(merged.end(), chunks[last]->begin(), chunks[last]->end());
        ++last;
    } else if (merged.size() < chunkSize / 2 && first > 0) {
        --first;
        merged.insert(merged.begin(), chunks[first]->begin(), chunks[first]->end());
    }
    std::vector<std::shared_ptr<Chunk>> pieces;
    if (!merged.empty()) {
        // At the end of the list (appending) chunks are cut full, which keeps locate's
        // estimate exact; elsewhere the pieces are cut evenly.
        const auto count = (merged.size() + chunkSize - 1) / chunkSize;
        const auto each =
            last == chunks.size() ? chunkSize : (merged.size() + count - 1) / count;
        for (std::size_t from = 0; from < merged.size(); from += each) {
            const auto to = std::min(from + each, merged.size());
            pieces.push_back(std::make_shared<Chunk>(
                std::make_move_iterator(merged.begin() + static_cast<std::ptrdiff_t>(from)),
                std::make_move_iterator(merged.begin() + static_cast<std::ptrdiff_t>(to))));
        }
    }
    chunks.erase(chunks.begin() + static_cast<std::ptrdiff_t>(first),
                 chunks.begin() + static_cast<std::ptrdiff_t>(last));
    chunks.insert(chunks.begin() + static_cast<std::ptrdiff_t>(first),
                  std::make_move_iterator(pieces.begin()), std::make_move_iterator(pieces.end()));
    tree.starts.resize(chunks.size());
    std::size_t start = first ? tree.starts[first - 1] + chunks[first - 1]->size() : 0;
    for (auto k = first; k < chunks.size(); ++k) {
        tree.starts[k] = start;
        start += chunks[k]->size();
    }
    tree.size = resized;
    countFull(tree, first);
}
std::pair<std::size_t, std::size_t> ParagraphList::sharedSpan(const ParagraphList &other) const {
    const auto n = size(), m = other.size();
    if (tree_ == other.tree_)
        return {n, 0};
    std::size_t prefix = 0, suffix = 0;
    while (prefix < n && prefix < m) {
        const auto [a, i] = locate(prefix);
        const auto [b, j] = other.locate(prefix);
        const auto &mine = tree_->chunks[a], &theirs = other.tree_->chunks[b];
        if (!i && !j && mine == theirs) {
            prefix += mine->size();
            continue;
        }
        if ((*mine)[i] != (*theirs)[j])
            break;
        ++prefix;
    }
    while (suffix < n - prefix && suffix < m - prefix) {
        const auto [a, i] = locate(n - 1 - suffix);
        const auto [b, j] = other.locate(m - 1 - suffix);
        const auto &mine = tree_->chunks[a], &theirs = other.tree_->chunks[b];
        if (mine == theirs && i + 1 == mine->size() && j + 1 == theirs->size() &&
            mine->size() <= std::min(n, m) - prefix - suffix) {
            suffix += mine->size();
            continue;
        }
        if ((*mine)[i] != (*theirs)[j])
            break;
        ++suffix;
    }
    return {prefix, suffix};
}
} // namespace wf
