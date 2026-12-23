#pragma once

#include <optional>
#include <string>

// Clipboard text parsing and truncated preview helpers.

namespace ClipTextUtils {

struct ParsedEntry {
    std::string entryId;
    std::string displayText;
    std::string imageFormat;
    bool isBinary = false;
};

struct TruncatedPreview {
    std::u16string text;
    std::optional<std::size_t> separatorStart;
};

std::string repairMalformedJson(const std::string &payload);
ParsedEntry parseEntry(const std::string &rawLine);
/// Keeps the first and last 50 lines of a large preview, marking the omitted
/// section and reporting the marker's start position.
TruncatedPreview truncatePreviewText(const std::u16string &text);

} // namespace ClipTextUtils
