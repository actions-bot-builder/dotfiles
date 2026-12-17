#include "clip_text_utils.h"

#include <dotfiles/safe_cxx_compat.hpp>

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonParseError>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace ClipTextUtils {
namespace {

SAFE_CXX_VOUCHED bool isValidJson(std::string_view text) {
    const QByteArray bytes(text.data(), static_cast<qsizetype>(text.size()));
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &error);
    return error.error == QJsonParseError::NoError && !document.isNull();
}

struct DecodedCodePoint {
    std::uint32_t value{};
    std::size_t length{};
};

// Reports the code point at offset, or nothing when the bytes there are not a
// well-formed sequence. The empty result replaces the (0, 0) sentinel callers
// used to test for, so a decoded zero can no longer be mistaken for a failure.
std::optional<DecodedCodePoint> decodeCodePoint(std::string_view text,
                                                std::size_t offset) {
    if (offset >= text.size()) {
        return std::nullopt;
    }

    const auto first = static_cast<unsigned char>(text.at(offset));
    if (first <= 0x7f) {
        return DecodedCodePoint{first, 1};
    }

    std::size_t length = 0;
    std::uint32_t value = 0;
    if ((first & 0xe0) == 0xc0) {
        length = 2;
        value = first & 0x1f;
    } else if ((first & 0xf0) == 0xe0) {
        length = 3;
        value = first & 0x0f;
    } else if ((first & 0xf8) == 0xf0) {
        length = 4;
        value = first & 0x07;
    } else {
        return std::nullopt;
    }

    if (length > text.size() - offset) {
        return std::nullopt;
    }
    for (std::size_t index = 1; index < length; ++index) {
        const auto continuation =
            static_cast<unsigned char>(text.at(offset + index));
        if ((continuation & 0xc0) != 0x80) {
            return std::nullopt;
        }
        value = (value << 6) | (continuation & 0x3f);
    }

    return DecodedCodePoint{value, length};
}

bool isValidUtf8(std::string_view text) {
    std::size_t offset = 0;
    while (offset < text.size()) {
        const std::optional<DecodedCodePoint> codePoint = decodeCodePoint(text, offset);
        if (!codePoint ||
            (codePoint->length == 2 && codePoint->value < 0x80) ||
            (codePoint->length == 3 && codePoint->value < 0x800) ||
            (codePoint->length == 4 && codePoint->value < 0x10000) ||
            (codePoint->value >= 0xd800 && codePoint->value <= 0xdfff) ||
            codePoint->value > 0x10ffff) {
            return false;
        }
        offset += codePoint->length;
    }
    return true;
}

bool isUnicodeWhitespace(std::uint32_t codePoint) {
    return (codePoint >= 0x09 && codePoint <= 0x0d) ||
           codePoint == 0x20 || codePoint == 0xa0 ||
           codePoint == 0x1680 ||
           (codePoint >= 0x2000 && codePoint <= 0x200a) ||
           codePoint == 0x2028 || codePoint == 0x2029 ||
           codePoint == 0x202f || codePoint == 0x205f ||
           codePoint == 0x3000;
}

std::string trimUnicodeWhitespace(std::string_view text) {
    std::size_t start = 0;
    while (start < text.size()) {
        const std::optional<DecodedCodePoint> codePoint = decodeCodePoint(text, start);
        if (!codePoint || !isUnicodeWhitespace(codePoint->value)) {
            break;
        }
        start += codePoint->length;
    }

    std::size_t end = text.size();
    while (end > start) {
        std::size_t codePointStart = end - 1;
        auto byte = static_cast<unsigned char>(text.at(codePointStart));
        while (codePointStart > start && (byte & 0xc0) == 0x80) {
            --codePointStart;
            byte = static_cast<unsigned char>(text.at(codePointStart));
        }
        const std::optional<DecodedCodePoint> codePoint =
            decodeCodePoint(text, codePointStart);
        if (!codePoint || !isUnicodeWhitespace(codePoint->value)) {
            break;
        }
        end = codePointStart;
    }

    return std::string(text.substr(start, end - start));
}

std::string asciiLowerCopy(std::string_view text) {
    std::string lowered;
    lowered.reserve(text.size());
    for (const char character : text) {
        const auto code = static_cast<unsigned char>(character);
        if (code >= 'A' && code <= 'Z') {
            lowered.push_back(static_cast<char>(code + ('a' - 'A')));
        } else {
            lowered.push_back(character);
        }
    }
    return lowered;
}

bool startsWithAsciiCaseInsensitive(std::string_view text, std::size_t offset,
                                    std::string_view prefix) {
    if (offset > text.size() || prefix.size() > text.size() - offset) {
        return false;
    }
    for (std::size_t index = 0; index < prefix.size(); ++index) {
        char actual = text.at(offset + index);
        if (actual >= 'A' && actual <= 'Z') {
            actual = static_cast<char>(actual + ('a' - 'A'));
        }
        if (actual != prefix.at(index)) {
            return false;
        }
    }
    return true;
}

std::optional<std::string> unwrapJsonFence(std::string_view text) {
    if (!text.starts_with("```")) {
        return std::nullopt;
    }

    std::size_t bodyStart = 3;
    if (startsWithAsciiCaseInsensitive(text, bodyStart, "json")) {
        bodyStart += 4;
    }
    while (bodyStart < text.size() &&
           (text.at(bodyStart) == ' ' || text.at(bodyStart) == '\t')) {
        ++bodyStart;
    }
    if (bodyStart < text.size() && text.at(bodyStart) == '\r') {
        ++bodyStart;
    }
    if (bodyStart >= text.size() || text.at(bodyStart) != '\n') {
        return std::nullopt;
    }
    ++bodyStart;

    const std::size_t closingFence = text.rfind("\n```");
    if (closingFence == std::string::npos || closingFence < bodyStart) {
        return std::nullopt;
    }
    std::size_t suffixStart = closingFence + 4;
    while (suffixStart < text.size() &&
           (text.at(suffixStart) == ' ' || text.at(suffixStart) == '\t')) {
        ++suffixStart;
    }
    if (suffixStart != text.size()) {
        return std::nullopt;
    }

    std::size_t bodyEnd = closingFence;
    if (bodyEnd > bodyStart && text.at(bodyEnd - 1) == '\r') {
        --bodyEnd;
    }
    return trimUnicodeWhitespace(text.substr(bodyStart, bodyEnd - bodyStart));
}

bool isWhitespaceEntityName(std::string_view name) {
    if (name == "nbsp") {
        return true;
    }
    if (name.empty() || name.at(0) != '#') {
        return false;
    }

    bool hexadecimal = false;
    std::size_t digitsStart = 1;
    if (digitsStart < name.size() && name.at(digitsStart) == 'x') {
        hexadecimal = true;
        ++digitsStart;
    }
    while (digitsStart < name.size() && name.at(digitsStart) == '0') {
        ++digitsStart;
    }
    const std::string_view digits = name.substr(digitsStart);
    if (hexadecimal) {
        return digits == "20" || digits == "a0" || digits == "9" ||
               digits == "a" || digits == "d";
    }
    return digits == "32" || digits == "160" || digits == "9" ||
           digits == "10" || digits == "13";
}

std::optional<std::size_t> encodedWhitespaceLength(std::string_view text,
                                                  std::size_t offset) {
    if (offset >= text.size() || text.at(offset) != '&') {
        return std::nullopt;
    }
    const std::size_t semicolon = text.find(';', offset + 1);
    if (semicolon == std::string::npos) {
        return std::nullopt;
    }
    const std::string name =
        asciiLowerCopy(text.substr(offset + 1, semicolon - offset - 1));
    if (!isWhitespaceEntityName(name)) {
        return std::nullopt;
    }
    return semicolon - offset + 1;
}

bool containsMarkdownHardBreak(std::string_view text) {
    for (std::size_t index = 0; index < text.size(); ++index) {
        if (text.at(index) != '\\') {
            continue;
        }
        std::size_t next = index + 1;
        while (next < text.size() &&
               (text.at(next) == ' ' || text.at(next) == '\t')) {
            ++next;
        }
        if (next < text.size() && text.at(next) == '\r') {
            ++next;
        }
        if (next < text.size() && text.at(next) == '\n') {
            return true;
        }
    }
    return false;
}

bool containsMarkdownIndentation(std::string_view text) {
    std::size_t lineStart = 0;
    while (lineStart <= text.size()) {
        std::size_t position = lineStart;
        while (position < text.size() &&
               (text.at(position) == ' ' || text.at(position) == '\t')) {
            ++position;
        }
        if (startsWithAsciiCaseInsensitive(text, position, "&#x20;") ||
            startsWithAsciiCaseInsensitive(text, position, "&#32;") ||
            startsWithAsciiCaseInsensitive(text, position, "&nbsp;")) {
            return true;
        }

        const std::size_t newline = text.find('\n', lineStart);
        if (newline == std::string::npos) {
            break;
        }
        lineStart = newline + 1;
    }
    return false;
}

bool isMarkdownEscapePunctuation(char character) {
    return character == '.' || character == '!' || character == '*' ||
           character == '`' || character == '<' || character == '>' ||
           character == '(' || character == ')' || character == '#' ||
           character == '_' || character == '&';
}

bool containsMarkdownStringEscape(std::string_view text) {
    for (std::size_t index = 0; index < text.size(); ++index) {
        if (text.at(index) != '\\' || index + 1 >= text.size()) {
            continue;
        }
        if (isMarkdownEscapePunctuation(text.at(index + 1))) {
            return true;
        }
        if (text.at(index + 1) == '\\' && index + 2 < text.size()) {
            const char escaped = text.at(index + 2);
            if (escaped == '"' || escaped == '\\' || escaped == 'n' ||
                escaped == 'r' || escaped == 't') {
                return true;
            }
        }
    }
    return false;
}

bool isAsciiPunctuation(unsigned char code) {
    return (code >= 0x21 && code <= 0x2f) ||
           (code >= 0x3a && code <= 0x40) ||
           (code >= 0x5b && code <= 0x60) ||
           (code >= 0x7b && code <= 0x7e);
}

bool isSupportedImageFormat(std::string_view format) {
    return format == "png" || format == "jpg" || format == "jpeg" ||
           format == "gif" || format == "bmp" || format == "webp";
}

} // namespace

std::string repairMalformedJson(const std::string &payload) {
    if (!isValidUtf8(payload)) {
        return payload;
    }

    // Preserve already-valid JSON byte-for-byte.
    if (isValidJson(payload)) {
        return payload;
    }
    std::string text = trimUnicodeWhitespace(payload);

    if (const auto fenced = unwrapJsonFence(text)) {
        text = *fenced;
    }

    // Only attempt repairs on JSON-like objects or arrays.
    if (text.empty() || (text.at(0) != '{' && text.at(0) != '[')) {
        return payload;
    }

    std::string repaired;
    repaired.reserve(text.size());
    bool inString = false;
    bool escaped = false;

    for (std::size_t index = 0; index < text.size(); ++index) {
        const char character = text.at(index);

        // Never alter JSON string contents or their escape sequences.
        if (inString) {
            repaired.push_back(character);
            if (escaped) {
                escaped = false;
            } else if (character == '\\') {
                escaped = true;
            } else if (character == '"') {
                inString = false;
            }
            continue;
        }

        if (character == '"') {
            inString = true;
            repaired.push_back(character);
            continue;
        }

        // Remove Markdown hard-break markers outside JSON strings.
        if (character == '\\') {
            std::size_t next = index + 1;
            while (next < text.size() &&
                   (text.at(next) == ' ' || text.at(next) == '\t')) {
                ++next;
            }
            // Preserve the line ending after removing only the Markdown
            // marker. For CRLF, the loop resumes at the carriage return.
            if (next < text.size() &&
                (text.at(next) == '\r' || text.at(next) == '\n')) {
                index = next - 1;
                continue;
            }
        }

        // Decode HTML-encoded whitespace only outside JSON strings.
        if (character == '&') {
            if (const auto length = encodedWhitespaceLength(text, index)) {
                repaired.push_back(' ');
                index += *length - 1;
                continue;
            }
        }

        repaired.push_back(character);
    }

    // ChatGPT's rich-text copy can serialize the entire JSON document as
    // Markdown, escaping punctuation and existing JSON escape sequences.
    // Reverse exactly one layer, but only when transport markers are present.
    if (containsMarkdownHardBreak(text) &&
        containsMarkdownIndentation(text) &&
        containsMarkdownStringEscape(text)) {
        std::string decoded;
        decoded.reserve(text.size());

        for (std::size_t index = 0; index < text.size(); ++index) {
            const char character = text.at(index);

            if (character == '\\' && index + 1 < text.size()) {
                const char next = text.at(index + 1);
                if (isAsciiPunctuation(static_cast<unsigned char>(next))) {
                    decoded.push_back(next);
                    ++index;
                    continue;
                }
            }

            decoded.push_back(character);
        }

        // The existing conservative repair handles the remaining structural
        // whitespace and hard breaks. Avoid recursion if nothing changed.
        if (decoded != text) {
            const std::string markdownCandidate = repairMalformedJson(decoded);
            if (isValidJson(markdownCandidate)) {
                return markdownCandidate;
            }
        }
    }

    // Never return an unsuccessful or partial repair.
    return isValidJson(repaired) ? repaired : payload;
}

ParsedEntry parseEntry(const std::string &rawLine) {
    std::string entryId;
    std::string content;
    std::size_t separator = rawLine.find('\t');
    if (separator != std::string::npos) {
        entryId = rawLine.substr(0, separator);
        content = rawLine.substr(separator + 1);
    } else {
        separator = rawLine.find(' ');
        if (separator != std::string::npos) {
            entryId = rawLine.substr(0, separator);
            content = rawLine.substr(separator + 1);
        } else {
            entryId = rawLine;
        }
    }

    const bool isBinary = content.starts_with("[[") && content.ends_with("]]") &&
                          content.find("binary data") != std::string::npos;
    std::string imageFormat;
    std::string display = content;
    if (isBinary) {
        const std::string inner =
            asciiLowerCopy(content.substr(2, content.size() - 4));
        std::size_t wordStart = 0;
        while (wordStart < inner.size()) {
            while (wordStart < inner.size() && inner.at(wordStart) == ' ') {
                ++wordStart;
            }
            if (wordStart >= inner.size()) {
                break;
            }
            std::size_t wordEnd = inner.find(' ', wordStart);
            if (wordEnd == std::string::npos) {
                wordEnd = inner.size();
            }
            const std::string word = inner.substr(wordStart, wordEnd - wordStart);
            if (isSupportedImageFormat(word)) {
                imageFormat = word;
                break;
            }
            wordStart = wordEnd + 1;
        }
        if (imageFormat.empty()) {
            imageFormat = "png";
        }
        display = "[Image: " + imageFormat + "]";
    }

    return {entryId, display, imageFormat, isBinary};
}

TruncatedPreview truncatePreviewText(const std::u16string &text) {
    constexpr std::size_t kPreviewEdgeLines = 50;
    constexpr std::size_t kPreviewMaxLines = 2 * kPreviewEdgeLines;

    std::size_t lineCount = 1;
    for (const char16_t character : text) {
        if (character == u'\n') {
            ++lineCount;
        }
    }
    if (lineCount <= kPreviewMaxLines) {
        return {text, std::nullopt};
    }

    std::size_t firstEnd = 0;
    bool foundFirstEnd = false;
    std::size_t seen = 0;
    for (std::size_t index = 0; index < text.size(); ++index) {
        if (text.at(index) == u'\n' && ++seen == kPreviewEdgeLines) {
            firstEnd = index;
            foundFirstEnd = true;
            break;
        }
    }

    std::size_t lastStart = 0;
    seen = 0;
    std::size_t index = text.size();
    while (index > 0) {
        --index;
        if (text.at(index) == u'\n' && ++seen == kPreviewEdgeLines) {
            lastStart = index + 1;
            break;
        }
    }
    if (!foundFirstEnd || lastStart <= firstEnd) {
        return {text, std::nullopt};
    }

    std::u16string preview = text.substr(0, firstEnd);
    preview.append(u"\n[...]\n");
    const std::size_t separatorStart = firstEnd + 1;
    preview.append(text.substr(lastStart));
    return {preview, separatorStart};
}

} // namespace ClipTextUtils
