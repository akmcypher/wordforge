#include "core/document/document.hpp"
#include <algorithm>
#include <stdexcept>
#include <unordered_map>
namespace wf {
void validateBookmarkName(const std::string &name) {
    const auto text = utf16(name);
    if (text.empty() || name.size() > 256 ||
        std::all_of(text.begin(), text.end(), [](auto ch) { return ch == u' '; }) ||
        std::any_of(text.begin(), text.end(), [](auto ch) { return ch < 32; }))
        throw std::invalid_argument(
            "Bookmark name must contain text, without controls (256 byte limit)");
}
Anchor Document::anchorAt(Position position, Affinity affinity) const {
    if (position.paragraph >= paragraphs.size())
        throw std::out_of_range("Anchor paragraph is missing");
    Anchor anchor{paragraphs[position.paragraph].id, position.offset, affinity};
    if (!resolve(anchor))
        throw std::out_of_range("Anchor must lie on a grapheme boundary");
    return anchor;
}
std::optional<Position> Document::resolve(const Anchor &anchor) const {
    if (static_cast<unsigned>(anchor.affinity) > 1)
        return {};
    for (std::size_t index = 0; index < paragraphs.size(); ++index) {
        if (paragraphs[index].id != anchor.paragraphId)
            continue;
        const auto boundaries = paragraphs[index].boundaries();
        if (!std::binary_search(boundaries.begin(), boundaries.end(), anchor.offset))
            return {};
        return Position{index, anchor.offset};
    }
    return {};
}
std::vector<Anchor *> Document::anchors() {
    std::vector<Anchor *> result;
    for (auto &bookmark : bookmarks) {
        result.push_back(&bookmark.anchor);
        if (bookmark.end)
            result.push_back(&*bookmark.end);
    }
    for (auto &comment : comments) {
        result.push_back(&comment.start);
        result.push_back(&comment.end);
    }
    for (auto &field : fields) {
        result.push_back(&field.start);
        result.push_back(&field.end);
    }
    for (auto &control : controls) {
        result.push_back(&control.start);
        result.push_back(&control.end);
    }
    for (auto &region : editableRegions) {
        result.push_back(&region.start);
        result.push_back(&region.end);
    }
    return result;
}
std::vector<const Anchor *> Document::anchors() const {
    std::vector<const Anchor *> result;
    for (const auto &bookmark : bookmarks) {
        result.push_back(&bookmark.anchor);
        if (bookmark.end)
            result.push_back(&*bookmark.end);
    }
    for (const auto &comment : comments) {
        result.push_back(&comment.start);
        result.push_back(&comment.end);
    }
    for (const auto &field : fields) {
        result.push_back(&field.start);
        result.push_back(&field.end);
    }
    for (const auto &control : controls) {
        result.push_back(&control.start);
        result.push_back(&control.end);
    }
    for (const auto &region : editableRegions) {
        result.push_back(&region.start);
        result.push_back(&region.end);
    }
    return result;
}
void validateCommentText(const std::u16string &text) {
    if (text.size() > 4000)
        throw std::invalid_argument("Comment text is limited to 4000 characters");
    for (auto ch : text)
        if (ch < 32 || ch == 0x7f || ch == 0xfffc)
            throw std::invalid_argument("Comment text contains a control character");
}
void validateCommentAuthor(const std::string &author) {
    const auto text = utf16(author);
    if (author.size() > 256 || std::any_of(text.begin(), text.end(), [](auto ch) { return ch < 32; }))
        throw std::invalid_argument("Comment author must be at most 256 bytes without controls");
}
std::vector<Position> Document::anchorPositionsIn(std::size_t first, std::size_t last) const {
    const auto all = anchors();
    std::vector<Position> positions(all.size(), Position{std::string::npos, 0});
    if (all.empty())
        return positions;
    std::unordered_map<std::uint64_t, std::size_t> indexes;
    for (auto index = first; index <= last && index < paragraphs.size(); ++index)
        indexes.emplace(paragraphs[index].id, index);
    std::unordered_map<std::uint64_t, std::vector<std::size_t>> boundariesByParagraph;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto *anchor = all[i];
        const auto found = indexes.find(anchor->paragraphId);
        if (found == indexes.end())
            continue;
        if (static_cast<unsigned>(anchor->affinity) > 1)
            throw std::invalid_argument("Dangling or invalid bookmark anchor");
        auto [cache, inserted] = boundariesByParagraph.try_emplace(anchor->paragraphId);
        if (inserted)
            cache->second = paragraphs[found->second].boundaries();
        if (!std::binary_search(cache->second.begin(), cache->second.end(), anchor->offset))
            throw std::invalid_argument("Bookmark anchor splits a grapheme");
        positions[i] = {found->second, anchor->offset};
    }
    return positions;
}
std::vector<Position> Document::bookmarkPositions() const {
    const auto all = anchors();
    if (all.empty())
        return {};
    std::unordered_map<std::uint64_t, std::size_t> indexes;
    for (std::size_t index = 0; index < paragraphs.size(); ++index)
        indexes.emplace(paragraphs[index].id, index);
    std::vector<Position> positions;
    std::unordered_map<std::uint64_t, std::vector<std::size_t>> boundariesByParagraph;
    positions.reserve(all.size());
    for (const auto *anchor : all) {
        const auto found = indexes.find(anchor->paragraphId);
        if (found == indexes.end() || static_cast<unsigned>(anchor->affinity) > 1)
            throw std::invalid_argument("Dangling or invalid bookmark anchor");
        auto [cache, inserted] = boundariesByParagraph.try_emplace(anchor->paragraphId);
        if (inserted)
            cache->second = paragraphs[found->second].boundaries();
        const auto &boundaries = cache->second;
        if (!std::binary_search(boundaries.begin(), boundaries.end(), anchor->offset))
            throw std::invalid_argument("Bookmark anchor splits a grapheme");
        positions.push_back({found->second, anchor->offset});
    }
    return positions;
}
const CharacterStyle &Document::styleAt(Position position) const {
    return runAt(position).style;
}
const Run &Document::runAt(Position position) const {
    const auto &runs = paragraphs.at(position.paragraph).runs;
    if (runs.empty())
        throw std::invalid_argument("Paragraph requires a text run");
    std::size_t offset = 0;
    for (const auto &run : runs) {
        if (position.offset >= offset && position.offset <= offset + run.text().size())
            return run;
        offset += run.text().size();
    }
    throw std::out_of_range("Caret outside paragraph");
}
std::uint64_t Editor::addBookmark(const std::string &name, Affinity affinity) {
    validateBookmarkName(name);
    if (std::any_of(document.bookmarks.begin(), document.bookmarks.end(),
                    [&](const auto &item) { return item.name == name; }))
        throw std::invalid_argument("A bookmark already has this name");
    const auto anchor = document.anchorAt(selection.focus, affinity);
    std::uint64_t id = 0;
    auto command = [&](Editor &editor) {
        editor.document.nextId = std::max(editor.document.nextId, editor.idHighWater_);
        id = editor.document.allocateId();
        editor.document.bookmarks.push_back({id, name, anchor});
    };
    if (inTransaction_)
        command(*this);
    else
        transact(command);
    return id;
}
void Editor::removeBookmark(std::uint64_t id) {
    auto command = [id](Editor &editor) {
        const auto removed = std::erase_if(editor.document.bookmarks,
                                           [id](const auto &item) { return item.id == id; });
        if (!removed)
            throw std::out_of_range("Bookmark is missing");
    };
    if (inTransaction_)
        command(*this);
    else
        transact(command);
}
bool Editor::goToBookmark(std::uint64_t id) {
    for (const auto &bookmark : document.bookmarks)
        if (bookmark.id == id) {
            if (auto position = document.resolve(bookmark.anchor)) {
                const auto end = bookmark.end ? document.resolve(*bookmark.end) : position;
                selection = {*position, end ? *end : *position};
                typingStyle = document.styleAt(*position);
                return true;
            }
            return false;
        }
    return false;
}
void Editor::remapBookmarks(const std::vector<Position> &previous, Position start, Position end,
                            Position insertedEnd) {
    const auto all = document.anchors();
    if (all.empty())
        return;
    // Anchors outside the edited paragraphs keep their paragraph and offset; those that
    // move land in the replacement, paragraphs start..insertedEnd.
    std::unordered_map<std::uint64_t, const Paragraph *> targets;
    std::unordered_map<std::uint64_t, std::vector<std::size_t>> boundariesByParagraph;
    for (auto index = start.paragraph; index <= insertedEnd.paragraph; ++index)
        targets.emplace(document.paragraphs[index].id, &document.paragraphs[index]);
    for (std::size_t index = 0; index < all.size(); ++index) {
        auto &anchor = *all[index];
        const auto old = previous[index];
        if (old.paragraph == std::string::npos || old < start ||
            (old > end && old.paragraph != end.paragraph))
            continue;
        if (old >= start && old <= end) {
            const auto target = anchor.affinity == Affinity::Before ? start : insertedEnd;
            anchor.paragraphId = document.paragraphs[target.paragraph].id;
            anchor.offset = target.offset;
        } else if (old > end && old.paragraph == end.paragraph) {
            anchor.paragraphId = document.paragraphs[insertedEnd.paragraph].id;
            anchor.offset = insertedEnd.offset + (old.offset - end.offset);
        }
        const auto target = targets.find(anchor.paragraphId);
        if (target == targets.end())
            throw std::logic_error("Bookmark transform lost its paragraph");
        auto [cache, inserted] = boundariesByParagraph.try_emplace(anchor.paragraphId);
        if (inserted)
            cache->second = target->second->boundaries();
        const auto &boundaries = cache->second;
        auto boundary = std::lower_bound(boundaries.begin(), boundaries.end(), anchor.offset);
        if (boundary == boundaries.end())
            throw std::logic_error("Bookmark transform exceeded its paragraph");
        if (*boundary != anchor.offset && anchor.affinity == Affinity::Before &&
            boundary != boundaries.begin())
            --boundary;
        anchor.offset = *boundary;
    }
}
std::uint64_t Editor::addComment(const std::u16string &text, const std::string &author,
                                 const std::string &date) {
    validateCommentText(text);
    validateCommentAuthor(author);
    std::uint64_t id = 0;
    auto command = [&](Editor &editor) {
        if (editor.document.comments.size() >= 10000)
            throw std::invalid_argument("Too many comments");
        const auto start = std::min(editor.selection.anchor, editor.selection.focus);
        const auto end = std::max(editor.selection.anchor, editor.selection.focus);
        editor.document.nextId = std::max(editor.document.nextId, editor.idHighWater_);
        id = editor.document.allocateId();
        editor.document.comments.push_back({id, author, date, text,
                                            editor.document.anchorAt(start, Affinity::Before),
                                            editor.document.anchorAt(end, Affinity::After)});
    };
    if (inTransaction_)
        command(*this);
    else
        transact(command);
    return id;
}
void Editor::setCommentText(std::uint64_t id, const std::u16string &text) {
    validateCommentText(text);
    auto command = [&](Editor &editor) {
        for (auto &comment : editor.document.comments)
            if (comment.id == id) {
                comment.text = text;
                return;
            }
        throw std::invalid_argument("Unknown comment");
    };
    if (inTransaction_)
        command(*this);
    else
        transact(command);
}
void Editor::deleteComment(std::uint64_t id) {
    auto command = [&](Editor &editor) {
        if (!std::erase_if(editor.document.comments, [&](const Comment &c) { return c.id == id; }))
            throw std::invalid_argument("Unknown comment");
    };
    if (inTransaction_)
        command(*this);
    else
        transact(command);
}
std::optional<Selection> Editor::commentRange(std::uint64_t id) const {
    for (const auto &comment : document.comments)
        if (comment.id == id) {
            const auto start = document.resolve(comment.start);
            const auto end = document.resolve(comment.end);
            if (!start || !end)
                return {};
            return Selection{*start, *end};
        }
    return {};
}
} // namespace wf
