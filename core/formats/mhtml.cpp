#include "core/formats/html.hpp"
#include "core/formats/plain_text.hpp"
#include <QByteArray>
#include <algorithm>
#include <map>
#include <stdexcept>

namespace wf {
namespace {
using Headers = std::map<std::string, std::string, std::less<>>;
constexpr std::size_t maxPartBytes = 4 * 1024 * 1024;

std::string_view trim(std::string_view text) {
    const auto first = text.find_first_not_of(" \t");
    if (first == std::string_view::npos)
        return {};
    return text.substr(first, text.find_last_not_of(" \t") - first + 1);
}

std::string lower(std::string_view text) {
    std::string result(text);
    for (auto &ch : result)
        if (ch >= 'A' && ch <= 'Z')
            ch += 'a' - 'A';
    return result;
}

std::string_view lineFrom(std::string_view &remaining) {
    const auto newline = remaining.find('\n');
    auto line = remaining.substr(0, newline);
    remaining.remove_prefix(newline == std::string_view::npos ? remaining.size() : newline + 1);
    if (line.ends_with('\r'))
        line.remove_suffix(1);
    return line;
}

Headers readHeaders(std::string_view &remaining) {
    const auto startSize = remaining.size();
    Headers headers;
    std::string *field = nullptr;
    while (!remaining.empty()) {
        const auto line = lineFrom(remaining);
        if (startSize - remaining.size() > 32 * 1024)
            throw std::invalid_argument("MHTML exceeds the header size limit");
        if (line.empty())
            return headers;
        if (line.starts_with(' ') || line.starts_with('\t')) {
            if (!field)
                throw std::invalid_argument("Unexpected MHTML header continuation");
            *field += ' ';
            field->append(trim(line));
            continue;
        }
        const auto colon = line.find(':');
        if (colon == 0 || colon == std::string_view::npos)
            throw std::invalid_argument("Malformed MHTML header");
        auto name = lower(line.substr(0, colon));
        auto [entry, added] = headers.try_emplace(name);
        if (!added && (name == "content-type" || name == "content-id" ||
                       name == "content-transfer-encoding"))
            throw std::invalid_argument("Duplicate MHTML content header");
        field = &entry->second;
        field->assign(trim(line.substr(colon + 1)));
    }
    throw std::invalid_argument("MHTML is missing the header separator");
}

struct MediaType {
    std::string name;
    Headers parameters;
};

MediaType mediaType(std::string_view header) {
    const auto semi = header.find(';');
    MediaType media{lower(trim(header.substr(0, semi))), {}};
    if (semi == std::string_view::npos)
        return media;
    header = trim(header.substr(semi + 1));
    while (!header.empty()) {
        const auto equals = header.find('=');
        if (equals == 0 || equals == std::string_view::npos ||
            header.substr(0, equals).find(';') != std::string_view::npos)
            throw std::invalid_argument("Malformed MHTML media type parameter");
        auto name = lower(trim(header.substr(0, equals)));
        header = trim(header.substr(equals + 1));
        std::string value;
        if (header.starts_with('"')) {
            std::size_t end = 1;
            for (; end < header.size() && header[end] != '"'; ++end) {
                if (header[end] == '\\' && ++end == header.size())
                    break;
                value += header[end];
            }
            if (end == header.size())
                throw std::invalid_argument("Unterminated MHTML media type parameter");
            header = trim(header.substr(end + 1));
        } else {
            const auto next = header.find(';');
            value = trim(header.substr(0, next));
            header = next == std::string_view::npos ? std::string_view{} : header.substr(next);
        }
        if (name.empty() || value.empty() ||
            !media.parameters.emplace(std::move(name), std::move(value)).second)
            throw std::invalid_argument("Invalid MHTML media type parameter");
        if (header.empty())
            return media;
        if (!header.starts_with(';'))
            throw std::invalid_argument("Malformed MHTML media type parameter");
        header = trim(header.substr(1));
    }
    return media;
}

int hex(char ch) {
    if (ch >= '0' && ch <= '9')
        return ch - '0';
    if (ch >= 'A' && ch <= 'F')
        return ch - 'A' + 10;
    if (ch >= 'a' && ch <= 'f')
        return ch - 'a' + 10;
    return -1;
}

std::string decodedPart(std::string_view body, std::string_view encoding) {
    if (encoding.empty() || encoding == "7bit" || encoding == "8bit" || encoding == "binary") {
        if (body.size() > maxPartBytes)
            throw std::invalid_argument("MHTML HTML part exceeds the 4 MiB import limit");
        return std::string(body);
    }
    std::string decoded;
    if (encoding == "base64") {
        QByteArray compact;
        for (const auto ch : body)
            if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n')
                compact += ch;
        const auto result = QByteArray::fromBase64Encoding(compact, QByteArray::AbortOnBase64DecodingErrors);
        if (!result)
            throw std::invalid_argument("Invalid MHTML base64 data");
        decoded = result.decoded.toStdString();
    } else if (encoding == "quoted-printable") {
        for (std::size_t i = 0; i < body.size(); ++i) {
            if (body[i] != '=') {
                decoded += body[i];
            } else if (body.substr(i + 1).starts_with("\r\n")) {
                i += 2;
            } else if (body.substr(i + 1).starts_with('\n')) {
                ++i;
            } else {
                if (i + 2 >= body.size() || hex(body[i + 1]) < 0 || hex(body[i + 2]) < 0)
                    throw std::invalid_argument("Invalid MHTML quoted-printable escape");
                decoded += static_cast<char>(16 * hex(body[i + 1]) + hex(body[i + 2]));
                i += 2;
            }
        }
    } else {
        throw std::invalid_argument("Unsupported MHTML transfer encoding");
    }
    if (decoded.size() > maxPartBytes)
        throw std::invalid_argument("MHTML HTML part exceeds the 4 MiB import limit");
    return decoded;
}
} // namespace

Document parseMhtml(std::string_view bytes) {
    if (bytes.size() > 16 * 1024 * 1024)
        throw std::invalid_argument("MHTML exceeds the 16 MiB archive limit");
    if (bytes.starts_with("\xef\xbb\xbf"))
        bytes.remove_prefix(3);
    auto messageHeaders = readHeaders(bytes);
    auto media = mediaType(messageHeaders["content-type"]);
    const auto boundary = media.parameters["boundary"];
    if (media.name != "multipart/related" || boundary.empty() || boundary.size() > 70 ||
        boundary.back() == ' ' ||
        boundary.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"
                                   "'()+_,-./:=? ") != std::string::npos)
        throw std::invalid_argument("MHTML requires a multipart/related archive with a valid boundary");
    const auto separator = "--" + boundary, end = separator + "--";
    const auto rootId = media.parameters["start"];
    std::optional<std::string_view> root;
    Headers rootHeaders;
    std::size_t partCount = 0;
    const char *part = nullptr;
    while (!bytes.empty()) {
        const auto position = bytes.data();
        auto line = lineFrom(bytes);
        const auto padding = line.find_last_not_of(" \t");
        line = line.substr(0, padding == std::string_view::npos ? 0 : padding + 1);
        if (line != separator && line != end)
            continue;
        if (part) {
            if (++partCount > 256)
                throw std::invalid_argument("MHTML exceeds the archive part limit");
            std::string_view content(part, position - part);
            if (content.ends_with('\n'))
                content.remove_suffix(1);
            if (content.ends_with('\r'))
                content.remove_suffix(1);
            auto headers = readHeaders(content);
            if ((rootId.empty() && partCount == 1) ||
                (!rootId.empty() && headers["content-id"] == rootId)) {
                if (root)
                    throw std::invalid_argument("MHTML has more than one root part");
                root = content;
                rootHeaders = std::move(headers);
            }
        }
        if (line == end) {
            auto type = mediaType(rootHeaders["content-type"]);
            if (!root || type.name != "text/html")
                throw std::invalid_argument("MHTML is missing its HTML root part");
            auto payload = decodedPart(*root, lower(rootHeaders["content-transfer-encoding"]));
            auto charset = type.parameters["charset"];
            if (!charset.empty() && lower(charset) != "utf-8")
                payload = utf8(decodePlainText(payload, charset).text);
            return parseHtml(payload);
        }
        part = bytes.data();
    }
    throw std::invalid_argument("MHTML is missing its closing boundary");
}

std::string serializeMhtml(const Document &document) {
    const auto html = serializeHtml(document);
    const auto base64 = QByteArray::fromStdString(html).toBase64();
    // The delimiter contains a hyphen, which cannot appear in the base64 payload.
    std::string result = "MIME-Version: 1.0\r\n"
                         "Content-Type: multipart/related; type=\"text/html\"; "
                         "boundary=\"wordforge-html\"\r\n\r\n"
                         "--wordforge-html\r\nContent-Type: text/html; charset=UTF-8\r\n"
                         "Content-Location: document.html\r\n"
                         "Content-Transfer-Encoding: base64\r\n\r\n";
    for (qsizetype offset = 0; offset < base64.size(); offset += 76) {
        result.append(base64.constData() + offset,
                      static_cast<std::size_t>(std::min<qsizetype>(76, base64.size() - offset)));
        result += "\r\n";
    }
    result += "--wordforge-html--\r\n";
    return result;
}
} // namespace wf
