#include "core/formats/mail_merge.hpp"
#include <map>
#include <string_view>

namespace wf {
MailMergeData readMailMergeCsv(const std::string &bytes) {
    if (bytes.size() > maxMailMergeCsvBytes)
        throw std::invalid_argument("The CSV file exceeds 16 MiB.");
    const auto text = utf16(bytes);
    auto cursor = std::size_t{0};
    if (!text.empty() && text.front() == u'\ufeff')
        ++cursor;

    MailMergeData data;
    std::map<std::u16string, std::size_t> names;
    while (cursor < text.size()) {
        // Blank lines (often a trailing one) are not records.
        if (text[cursor] == u'\r' || text[cursor] == u'\n') {
            ++cursor;
            continue;
        }
        std::vector<std::u16string> row;
        while (true) {
            std::u16string value;
            const bool quoted = cursor < text.size() && text[cursor] == u'"';
            if (quoted)
                ++cursor;
            bool closed = !quoted;
            while (cursor < text.size()) {
                char16_t ch = text[cursor];
                if (!quoted && (ch == u',' || ch == u'\r' || ch == u'\n'))
                    break;
                ++cursor;
                if (ch == u'"') {
                    if (!quoted)
                        throw std::invalid_argument("A CSV quote must start a field.");
                    if (cursor == text.size() || text[cursor] != u'"') {
                        closed = true;
                        break;
                    }
                    ++cursor;
                }
                if (ch == u'\r') {
                    if (cursor < text.size() && text[cursor] == u'\n')
                        ++cursor;
                    ch = u'\n';
                }
                if (ch < 32 && ch != u'\t' && ch != u'\n')
                    throw std::invalid_argument("The CSV contains an unsupported control character.");
                value += ch;
            }
            if (!closed)
                throw std::invalid_argument("A CSV field has an unclosed quote.");
            row.push_back(std::move(value));
            if (cursor == text.size())
                break;
            const char16_t separator = text[cursor++];
            if (separator == u',')
                continue;
            if (separator != u'\r' && separator != u'\n')
                throw std::invalid_argument("Expected a comma or line ending after a CSV quote.");
            if (separator == u'\r' && cursor < text.size() && text[cursor] == u'\n')
                ++cursor;
            break;
        }
        if (data.columns.empty()) {
            for (const auto &name : row)
                if (name.find_first_not_of(u" \t") == std::u16string::npos ||
                    name.find_first_of(u"{}\n\t\ufffc") != std::u16string::npos ||
                    !names.try_emplace(name, names.size()).second)
                    throw std::invalid_argument("CSV column names must be unique, nonempty, and usable as fields.");
            data.columns = std::move(row);
        } else {
            if (row.size() != data.columns.size())
                throw std::invalid_argument("CSV record " + std::to_string(data.records.size() + 1) +
                                            " has the wrong number of columns.");
            if (data.records.size() == 10000)
                throw std::invalid_argument("The CSV file contains more than 10,000 records.");
            data.records.push_back(std::move(row));
        }
    }
    if (data.records.empty())
        throw std::invalid_argument("The CSV file needs a header and at least one record.");
    return data;
}

Document mergeMailRecord(const Document &document, const MailMergeData &data, std::size_t record) {
    const auto &values = data.records.at(record);
    std::map<std::u16string_view, std::size_t, std::less<>> columns;
    for (std::size_t column = 0; column < data.columns.size(); ++column)
        columns.emplace(data.columns[column], column);

    struct Replacement {
        Selection range;
        std::size_t column;
    };
    std::vector<Replacement> fields;
    for (std::size_t paragraph = 0; paragraph < document.paragraphs.size(); ++paragraph) {
        const auto text = document.paragraphs[paragraph].text();
        std::size_t cursor = 0;
        while ((cursor = text.find(u"{{", cursor)) != std::u16string::npos) {
            const auto end = text.find(u"}}", cursor + 2);
            if (end == std::u16string::npos)
                break;
            const auto name = std::u16string_view(text).substr(cursor + 2, end - cursor - 2);
            const auto column = columns.find(name);
            if (column == columns.end())
                throw std::invalid_argument("CSV column not found for field “" +
                                            utf8(std::u16string(name)) + "”.");
            fields.push_back({{{paragraph, cursor}, {paragraph, end + 2}}, column->second});
            cursor = end + 2;
        }
    }
    if (fields.empty())
        throw std::invalid_argument("Insert at least one merge field in the document body.");

    Editor editor;
    editor.reset(document);
    editor.document.trackChanges = false;
    editor.transact([&](Editor &candidate) {
        // Right-to-left edits keep all earlier paragraph indices and offsets valid.
        for (auto field = fields.rbegin(); field != fields.rend(); ++field) {
            candidate.selection = field->range;
            const auto start = field->range.anchor;
            candidate.typingStyle = candidate.document.styleAt({start.paragraph, start.offset + 1});
            candidate.replace(values.at(field->column));
        }
    });
    editor.document.trackChanges = document.trackChanges;
    return std::move(editor.document);
}
} // namespace wf
