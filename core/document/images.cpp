#include "core/document/document.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <unordered_set>
namespace wf {
Run::Run(std::u16string value, CharacterStyle character)
    : style(std::move(character)), content_(TextContent{std::move(value)}) {}
const std::u16string &Run::text() const {
    static const std::u16string object = u"\ufffc";
    if (const auto *text = std::get_if<TextContent>(&content_))
        return text->value;
    return object;
}
const InlineImage *Run::image() const {
    return std::get_if<InlineImage>(&content_);
}
const NoteReference *Run::note() const {
    return std::get_if<NoteReference>(&content_);
}
const Equation *Run::equation() const {
    return std::get_if<Equation>(&content_);
}
Run Run::fromEquation(Equation equation, CharacterStyle style) {
    validateEquation(equation.linear);
    Run run({}, std::move(style));
    run.content_ = std::move(equation);
    return run;
}
bool Run::atom() const {
    return !std::holds_alternative<TextContent>(content_);
}
Run Run::fromNote(NoteReference note, CharacterStyle style) {
    if (!note.id)
        throw std::invalid_argument("Invalid footnote reference");
    Run run({}, std::move(style));
    run.content_ = note;
    return run;
}
void validateFootnoteText(const std::u16string &text) {
    if (text.size() > 2000)
        throw std::invalid_argument("Footnote text is limited to 2000 characters");
    for (auto ch : text)
        if (ch < 32 || ch == 0x7f || ch == 0xfffc)
            throw std::invalid_argument("Footnote text contains a control character");
}
const Footnote *Document::footnote(std::uint64_t id) const {
    for (const auto &note : footnotes)
        if (note.id == id)
            return &note;
    return nullptr;
}
void validateInlineImage(const InlineImage &image) {
    if (!image.resourceId || !std::isfinite(image.width) || !std::isfinite(image.height) ||
        image.width < 1 || image.height < 1 || image.width > 2880 || image.height > 2880 ||
        image.description.size() > 4096)
        throw std::invalid_argument("Invalid image reference or dimensions");
    if (const auto &f = image.floating) {
        if (static_cast<unsigned>(f->horizontal) > 2 || static_cast<unsigned>(f->vertical) > 2 ||
            static_cast<unsigned>(f->wrap) > 2 || !std::isfinite(f->x) || !std::isfinite(f->y) ||
            std::abs(f->x) > 2880 || std::abs(f->y) > 2880)
            throw std::invalid_argument("Invalid floating image position");
        for (double d : {f->distanceTop, f->distanceBottom, f->distanceLeft, f->distanceRight})
            if (!std::isfinite(d) || d < 0 || d > 2880)
                throw std::invalid_argument("Invalid floating image distance");
    }
    for (auto ch : utf16(image.description))
        if (ch < 32)
            throw std::invalid_argument("Image description contains a control character");
}
namespace {
// The selected atom (or the one just before or after the caret) that `kind` accepts.
template <typename Kind>
std::optional<std::pair<std::size_t, std::size_t>> selectedAtom(const Editor &editor, Kind kind) {
    const auto start = std::min(editor.selection.anchor, editor.selection.focus);
    const auto end = std::max(editor.selection.anchor, editor.selection.focus);
    if (start.paragraph != end.paragraph || start.paragraph >= editor.document.paragraphs.size() ||
        (start != end && end.offset - start.offset != 1))
        return {};
    std::size_t offset = 0;
    const auto &runs = editor.document.paragraphs[start.paragraph].runs;
    for (std::size_t index = 0; index < runs.size(); ++index) {
        if (kind(runs[index]) &&
            ((start.offset == offset && (start == end || end.offset == offset + 1)) ||
             (start == end && start.offset == offset + 1)))
            return std::pair{start.paragraph, index};
        offset += runs[index].text().size();
    }
    return {};
}
std::optional<std::pair<std::size_t, std::size_t>> selected(const Editor &editor) {
    return selectedAtom(editor, [](const Run &run) { return run.image() != nullptr; });
}
std::optional<std::pair<std::size_t, std::size_t>> selectedEquationRun(const Editor &editor) {
    return selectedAtom(editor, [](const Run &run) { return run.equation() != nullptr; });
}
} // namespace
Run Run::fromImage(InlineImage image, CharacterStyle style) {
    validateInlineImage(image);
    Run run({}, std::move(style));
    run.content_ = std::move(image);
    return run;
}
void Run::setImage(InlineImage image) {
    validateInlineImage(image);
    content_ = std::move(image);
}

Run Run::slice(std::size_t start, std::size_t end) const {
    if (start > end || end > text().size())
        throw std::out_of_range("Invalid inline slice");
    if (atom()) {
        if (start != 0 || end != 1)
            throw std::invalid_argument("Cannot split an image atom");
        return *this;
    }
    Run part(text().substr(start, end - start), style);
    part.direct = direct;
    part.characterStyle = characterStyle;
    part.link = link;
    part.inserted = inserted;
    part.deleted = deleted;
    part.formatChange = formatChange;
    return part;
}
void Run::appendText(const std::u16string &text) {
    auto *value = std::get_if<TextContent>(&content_);
    if (!value)
        throw std::logic_error("Cannot append text to an image atom");
    value->value += text;
}
void validateImageResource(const ImageResource &resource) {
    if (resource.png.size() < 24 || resource.png.size() > 16 * 1024 * 1024 ||
        resource.png.compare(0, 8, std::string("\x89PNG\r\n\x1a\n", 8)) ||
        resource.png.compare(12, 4, "IHDR") || !resource.pixelWidth || !resource.pixelHeight ||
        resource.pixelWidth > 16384 || resource.pixelHeight > 16384 ||
        static_cast<std::uint64_t>(resource.pixelWidth) * resource.pixelHeight > 25000000)
        throw std::invalid_argument("Unsupported image data or decoded size (25 megapixel limit)");
    auto dimension = [&](std::size_t offset) {
        std::uint32_t value = 0;
        for (std::size_t index = offset; index < offset + 4; ++index)
            value = (value << 8) | static_cast<unsigned char>(resource.png[index]);
        return value;
    };
    if (dimension(16) != resource.pixelWidth || dimension(20) != resource.pixelHeight)
        throw std::invalid_argument("PNG dimensions do not match resource metadata");
}
void Document::pruneUnusedImages() {
    if (!revisions.empty()) {
        std::unordered_set<std::uint64_t> marks;
        for (const auto &paragraph : paragraphs) {
            if (paragraph.formatChange)
                marks.insert(paragraph.formatChange->revision);
            for (const auto &run : paragraph.runs) {
                marks.insert(run.inserted);
                marks.insert(run.deleted);
                if (run.formatChange)
                    marks.insert(run.formatChange->revision);
            }
        }
        std::erase_if(revisions, [&](const Revision &r) { return !marks.contains(r.id); });
    }
    if (images.empty() && footnotes.empty())
        return;
    std::unordered_set<std::uint64_t> used;
    for (const auto &paragraph : paragraphs)
        for (const auto &run : paragraph.runs)
            if (run.image())
                used.insert(run.image()->resourceId);
            else if (run.note())
                used.insert(run.note()->id);
    if (!images.empty())
        forEachBand(*this, [&](const PageBand &band) {
            if (band.content)
                for (const auto &paragraph : band.content->paragraphs)
                    for (const auto &run : paragraph.runs)
                        if (run.image())
                            used.insert(run.image()->resourceId);
        });
    std::erase_if(images, [&](const auto &entry) { return !used.contains(entry.first); });
    std::erase_if(footnotes, [&](const Footnote &note) { return !used.contains(note.id); });
}
std::vector<std::size_t> Paragraph::boundaries() const {
    auto result = graphemeBoundaries(text());
    std::size_t offset = 0;
    for (const auto &run : runs) {
        if (run.atom()) {
            result.push_back(offset);
            result.push_back(offset + 1);
        }
        offset += run.text().size();
    }
    std::sort(result.begin(), result.end());
    result.erase(std::unique(result.begin(), result.end()), result.end());
    return result;
}
std::size_t previousGrapheme(const Paragraph &paragraph, std::size_t offset) {
    const auto boundaries = paragraph.boundaries();
    if (offset > boundaries.back())
        throw std::out_of_range("Caret outside paragraph");
    const auto found = std::lower_bound(boundaries.begin(), boundaries.end(), offset);
    return found == boundaries.begin() ? 0 : *std::prev(found);
}
std::size_t nextGrapheme(const Paragraph &paragraph, std::size_t offset) {
    const auto boundaries = paragraph.boundaries();
    if (offset > boundaries.back())
        throw std::out_of_range("Caret outside paragraph");
    const auto found = std::upper_bound(boundaries.begin(), boundaries.end(), offset);
    return found == boundaries.end() ? offset : *found;
}
std::uint64_t Editor::insertImage(std::shared_ptr<const ImageResource> resource, double width,
                                  double height, const std::string &description) {
    if (!resource)
        throw std::invalid_argument("Missing image resource");
    validateImageResource(*resource);
    const auto frozen = std::make_shared<const ImageResource>(*resource);
    std::uint64_t id = 0;
    auto command = [&](Editor &editor) {
        editor.document.nextId = std::max(editor.document.nextId, editor.idHighWater_);
        id = editor.document.allocateId();
        auto run = Run::fromImage({id, width, height, description}, editor.typingStyle);
        editor.document.images.emplace(id, frozen);
        editor.replace(u""); // the selection, as a tracked deletion when tracking
        const auto start = editor.selection.focus;
        editor.replaceRange(u"\ufffc", editor.selection, &run);
        editor.selection = {start, {start.paragraph, start.offset + 1}};
    };
    if (inTransaction_)
        command(*this);
    else
        transact(command);
    return id;
}
std::optional<InlineImage> Editor::selectedImage() const {
    const auto location = selected(*this);
    if (!location)
        return {};
    return *document.paragraphs[location->first].runs[location->second].image();
}
void Editor::setImagePlacement(std::optional<FloatingImage> placement) {
    auto command = [&](Editor &editor) {
        const auto location = selected(editor);
        if (!location)
            throw std::invalid_argument("Select a picture first");
        if (placement && editor.document.paragraphs[location->first].cell)
            throw std::invalid_argument("Floating pictures require a body paragraph");
        const auto &old = editor.document.paragraphs[location->first].runs[location->second];
        auto image = *old.image();
        if (image.floating == placement)
            return;
        image.floating = placement;
        auto &paragraph = editor.document.paragraphs.edit(location->first);
        paragraph.runs[location->second].setImage(std::move(image));
        paragraph.revision = editor.document.revision = ++editor.serial_;
    };
    if (inTransaction_)
        command(*this);
    else
        transact(command);
}
void Editor::resizeImage(double width, double height) {
    auto command = [&](Editor &editor) {
        const auto location = selected(editor);
        if (!location)
            throw std::invalid_argument("Select a picture first");
        auto &paragraph = editor.document.paragraphs.edit(location->first);
        auto &run = paragraph.runs[location->second];
        auto image = *run.image();
        if (image.width == width && image.height == height)
            return;
        image.width = width;
        image.height = height;
        run.setImage(std::move(image));
        paragraph.revision = editor.document.revision = ++editor.serial_;
    };
    if (inTransaction_)
        command(*this);
    else
        transact(command);
}

void Editor::replaceImage(ImageResource resource) {
    validateImageResource(resource);
    auto frozen = std::make_shared<const ImageResource>(std::move(resource));
    auto command = [&](Editor &editor) {
        const auto location = selected(editor);
        if (!location)
            throw std::invalid_argument("Select a picture first");
        auto image = *editor.document.paragraphs[location->first].runs[location->second].image();
        if (*editor.document.images.at(image.resourceId) == *frozen)
            return;
        editor.document.nextId = std::max(editor.document.nextId, editor.idHighWater_);
        image.resourceId = editor.document.allocateId();
        editor.document.images.emplace(image.resourceId, frozen);
        auto &paragraph = editor.document.paragraphs.edit(location->first);
        paragraph.runs[location->second].setImage(std::move(image));
        paragraph.revision = editor.document.revision = ++editor.serial_;
    };
    if (inTransaction_)
        command(*this);
    else
        transact(command);
}

namespace {
// The footnote reference at, just before, or selected at the caret.
std::optional<std::uint64_t> noteAt(const Editor &editor) {
    const auto start = std::min(editor.selection.anchor, editor.selection.focus);
    const auto end = std::max(editor.selection.anchor, editor.selection.focus);
    if (start.paragraph != end.paragraph || start.paragraph >= editor.document.paragraphs.size() ||
        (start != end && end.offset - start.offset != 1))
        return {};
    std::size_t offset = 0;
    std::optional<std::uint64_t> before;
    for (const auto &run : editor.document.paragraphs[start.paragraph].runs) {
        if (run.note()) {
            if (start != end && start.offset == offset)
                return run.note()->id;
            if (start == end && start.offset == offset + 1)
                return run.note()->id; // just after it: the usual place after typing it
            if (start == end && start.offset == offset)
                before = run.note()->id;
        }
        offset += run.text().size();
    }
    return before;
}
} // namespace
std::uint64_t Editor::insertFootnote(const std::u16string &text, bool endnote) {
    validateFootnoteText(text);
    std::uint64_t id = 0;
    auto command = [&](Editor &editor) {
        if (editor.document.footnotes.size() >= 10000)
            throw std::invalid_argument("Too many footnotes");
        editor.document.nextId = std::max(editor.document.nextId, editor.idHighWater_);
        id = editor.document.allocateId();
        auto style = editor.typingStyle;
        auto run = Run::fromNote({id, endnote}, style);
        editor.document.footnotes.push_back({id, text});
        editor.replace(u""); // the selection, as a tracked deletion when tracking
        const auto start = editor.selection.focus;
        editor.replaceRange(u"\ufffc", editor.selection, &run);
        const Position after{start.paragraph, start.offset + 1};
        editor.selection = {after, after};
    };
    if (inTransaction_)
        command(*this);
    else
        transact(command);
    return id;
}
void Editor::insertEquation(const Equation &equation) {
    validateEquation(equation.linear);
    auto command = [&](Editor &editor) {
        auto run = Run::fromEquation(equation, editor.typingStyle);
        editor.replace(u""); // the selection, as a tracked deletion when tracking
        const auto start = editor.selection.focus;
        editor.replaceRange(u"￼", editor.selection, &run);
        const Position after{start.paragraph, start.offset + 1};
        editor.selection = {after, after};
    };
    if (inTransaction_)
        command(*this);
    else
        transact(command);
}
std::optional<Equation> Editor::selectedEquation() const {
    const auto location = selectedEquationRun(*this);
    if (!location)
        return {};
    return *document.paragraphs[location->first].runs[location->second].equation();
}
void Editor::setEquation(const Equation &equation) {
    validateEquation(equation.linear);
    auto command = [&](Editor &editor) {
        const auto location = selectedEquationRun(editor);
        if (!location)
            throw std::invalid_argument("Select an equation first");
        auto &paragraph = editor.document.paragraphs.edit(location->first);
        auto &run = paragraph.runs[location->second];
        if (*run.equation() == equation)
            return;
        run.content_ = equation;
        paragraph.revision = editor.document.revision = ++editor.serial_;
    };
    if (inTransaction_)
        command(*this);
    else
        transact(command);
}
std::optional<std::uint64_t> Editor::selectedFootnote() const {
    return noteAt(*this);
}
void Editor::setFootnoteText(std::uint64_t id, const std::u16string &text) {
    validateFootnoteText(text);
    auto command = [&](Editor &editor) {
        for (auto &note : editor.document.footnotes)
            if (note.id == id) {
                note.text = text;
                editor.document.revision = ++editor.serial_;
                return;
            }
        throw std::invalid_argument("Unknown footnote");
    };
    if (inTransaction_)
        command(*this);
    else
        transact(command);
}
} // namespace wf
