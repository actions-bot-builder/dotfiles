#include "clip_text_utils.h"

#include <QtTest>

#include <string>
#include <vector>

namespace {
std::u16string widenAscii(const std::string &text) {
    std::u16string widened;
    widened.reserve(text.size());
    for (const char character : text) {
        widened.push_back(static_cast<char16_t>(character));
    }
    return widened;
}
} // namespace

class ClipTextUtilsTest : public QObject {
    Q_OBJECT

private slots:
    void repairsMarkdownJsonWhitespace();
    void preservesValidAndUnrepairableJsonPayloads();
    void parsesTabSeparatedBinaryEntries();
    void parsesSpaceSeparatedTextEntries();
    void preservesShortPreviews();
    void trimsLargePreviewsToTheirEdges();
};

void ClipTextUtilsTest::repairsMarkdownJsonWhitespace() {
    const std::string payload =
        "{&nbsp;&#32;&#x20;&#160;&#xA0;\"value\":&#9;&#10;&#13;1}";
    const std::string expected = "{     \"value\":   1}";

    QVERIFY(ClipTextUtils::repairMalformedJson(payload) == expected);

    const std::string fenced = "```json\n{\"value\": true}\n```";
    const std::string fencedExpected = "{\"value\": true}";
    QVERIFY(ClipTextUtils::repairMalformedJson(fenced) == fencedExpected);
}

void ClipTextUtilsTest::preservesValidAndUnrepairableJsonPayloads() {
    const std::string valid = " \n{\"value\": \"&#x20;\"}\n ";
    QVERIFY(ClipTextUtils::repairMalformedJson(valid) == valid);

    const std::string invalid = "{\"value\": }";
    QVERIFY(ClipTextUtils::repairMalformedJson(invalid) == invalid);

    const std::string invalidString = "{\"value\": \"first\\\nsecond\"}";
    QVERIFY(ClipTextUtils::repairMalformedJson(invalidString) == invalidString);

    const std::string invalidUtf8 =
        std::string("{\"value\": \"") + static_cast<char>(0xff) + "\"}";
    QVERIFY(ClipTextUtils::repairMalformedJson(invalidUtf8) == invalidUtf8);
}

void ClipTextUtilsTest::parsesTabSeparatedBinaryEntries() {
    const std::string rawLine = "entry-id\t[[ 1024 bytes WEBP binary data ]]";

    const ClipTextUtils::ParsedEntry entry = ClipTextUtils::parseEntry(rawLine);

    QVERIFY(entry.entryId == "entry-id");
    QVERIFY(entry.displayText == "[Image: webp]");
    QVERIFY(entry.isBinary);
    QVERIFY(entry.imageFormat == "webp");
}

void ClipTextUtilsTest::parsesSpaceSeparatedTextEntries() {
    const std::string rawLine = "entry-id clipboard text";

    const ClipTextUtils::ParsedEntry entry = ClipTextUtils::parseEntry(rawLine);

    QVERIFY(entry.entryId == "entry-id");
    QVERIFY(entry.displayText == "clipboard text");
    QVERIFY(!entry.isBinary);
    QVERIFY(entry.imageFormat.empty());
}

void ClipTextUtilsTest::preservesShortPreviews() {
    const std::u16string text = u"first\nsecond";

    const ClipTextUtils::TruncatedPreview preview =
        ClipTextUtils::truncatePreviewText(text);

    QVERIFY(preview.text == text);
    QVERIFY(!preview.separatorStart.has_value());
}

void ClipTextUtilsTest::trimsLargePreviewsToTheirEdges() {
    std::vector<std::u16string> lines;
    std::u16string text;
    for (int line = 0; line < 101; ++line) {
        lines.push_back(widenAscii("line-" + std::to_string(line)));
        if (line > 0) {
            text.push_back(u'\n');
        }
        text += lines.back();
    }

    const ClipTextUtils::TruncatedPreview preview =
        ClipTextUtils::truncatePreviewText(text);

    std::u16string expected;
    for (std::size_t line = 0; line < 50; ++line) {
        if (!expected.empty()) {
            expected.push_back(u'\n');
        }
        expected += lines.at(line);
    }
    expected.append(u"\n[...]\n");
    for (std::size_t line = 51; line < lines.size(); ++line) {
        if (line > 51) {
            expected.push_back(u'\n');
        }
        expected += lines.at(line);
    }

    QVERIFY(preview.text == expected);
    QVERIFY(preview.separatorStart.has_value());
    QVERIFY(preview.text.substr(*preview.separatorStart, 5) == u"[...]");
}

QTEST_APPLESS_MAIN(ClipTextUtilsTest)

#include "clip_text_utils_test.moc"
