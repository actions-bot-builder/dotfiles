#include <common-qt/text_file_codec.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>

#include <QByteArray>
#include <QSet>

namespace CommonUi {

namespace {

constexpr std::array<char, 3> kUtf8Bom{'\xEF', '\xBB', '\xBF'};
constexpr std::array<char, 2> kUtf16LeBom{'\xFF', '\xFE'};
constexpr std::array<char, 2> kUtf16BeBom{'\xFE', '\xFF'};

template <std::size_t Size>
bool startsWithBytes(const QByteArray &bytes, const std::array<char, Size> &prefix) {
  if (bytes.size() < static_cast<qsizetype>(Size)) {
    return false;
  }
  for (std::size_t index = 0; index < Size; ++index) {
    if (bytes.at(static_cast<qsizetype>(index)) != prefix.at(index)) {
      return false;
    }
  }
  return true;
}

template <std::size_t Size>
void appendBytes(QByteArray &destination, const std::array<char, Size> &source) {
  for (std::size_t index = 0; index < Size; ++index) {
    destination.append(source.at(index));
  }
}

/// Splits `text` into lines plus the exact ending each line was terminated by
/// ("\n", "\r\n" or a lone "\r"). lines.size() == endings.size() + 1: the last
/// line has no ending unless the text ends with a newline, in which case it is
/// an empty last line.
void splitWithEndings(const QString &text, QStringList &lines, QVector<QString> &endings) {
  lines.clear();
  endings.clear();
  QString current;
  current.reserve(64);
  for (int i = 0; i < text.size(); ++i) {
    const QChar character = text.at(i);
    if (character == QLatin1Char('\r')) {
      lines.append(current);
      current.clear();
      if (i + 1 < text.size() && text.at(i + 1) == QLatin1Char('\n')) {
        endings.append(QString::fromLatin1("\r\n"));
        ++i;
      } else {
        endings.append(QString::fromLatin1("\r"));
      }
    } else if (character == QLatin1Char('\n')) {
      lines.append(current);
      current.clear();
      endings.append(QString::fromLatin1("\n"));
    } else {
      current.append(character);
    }
  }
  lines.append(current);
}

/// Concatenates `text` with `endings`, which terminate every line but the last.
QString joinWithEndings(const QStringList &lines, const QVector<QString> &endings) {
  QString restored;
  for (int i = 0; i < lines.size(); ++i) {
    restored += lines.at(i);
    if (i < endings.size()) {
      restored += endings.at(i);
    }
  }
  return restored;
}

/// Every line of `edited` that is also a line of `original` maps to its
/// original index, so its own line ending can be reused. Unchanged text at
/// either end is matched directly and the changed middle by an LCS, which keeps
/// the mapping right for the usual local edit without a quadratic walk over a
/// wholesale rewrite.
QVector<int> matchLines(const QStringList &original, const QStringList &edited) {
  QVector<int> match(edited.size(), -1);

  int prefix = 0;
  while (prefix < original.size() && prefix < edited.size() &&
         original.at(prefix) == edited.at(prefix)) {
    match[prefix] = prefix;
    ++prefix;
  }

  int suffix = 0;
  while (suffix < original.size() - prefix && suffix < edited.size() - prefix &&
         original.at(original.size() - 1 - suffix) == edited.at(edited.size() - 1 - suffix)) {
    match[edited.size() - 1 - suffix] = original.size() - 1 - suffix;
    ++suffix;
  }

  const int aStart = prefix;
  const int aEnd = original.size() - suffix;
  const int bStart = prefix;
  const int bEnd = edited.size() - suffix;
  constexpr qint64 kMaxLcsCells = 250000;
  if (aEnd <= aStart || bEnd <= bStart ||
      static_cast<qint64>(aEnd - aStart) * (bEnd - bStart) > kMaxLcsCells) {
    return match;
  }

  const int aCount = aEnd - aStart;
  const int bCount = bEnd - bStart;
  const int width = bCount + 1;
  QVector<int> lcs((aCount + 1) * width, 0);
  for (int i = aCount - 1; i >= 0; --i) {
    for (int j = bCount - 1; j >= 0; --j) {
      lcs[i * width + j] = original.at(aStart + i) == edited.at(bStart + j)
                               ? lcs[(i + 1) * width + j + 1] + 1
                               : std::max(lcs[(i + 1) * width + j],
                                          lcs[i * width + j + 1]);
    }
  }
  int i = 0;
  int j = 0;
  while (i < aCount && j < bCount) {
    if (original.at(aStart + i) == edited.at(bStart + j)) {
      match[bStart + j] = aStart + i;
      ++i;
      ++j;
    } else if (lcs[(i + 1) * width + j] >= lcs[i * width + j + 1]) {
      ++i;
    } else {
      ++j;
    }
  }
  return match;
}

bool isLatin1Representable(const QString &text) {
  for (const QChar character : text) {
    if (character.unicode() > 0xFF) {
      return false;
    }
  }
  return true;
}

/// True when every high surrogate is followed by a low one (and no low
/// surrogate stands alone). A lone surrogate cannot be encoded as UTF-8: Qt
/// would write U+FFFD instead, losing the original code unit.
bool hasValidSurrogates(const QString &text) {
  for (int i = 0; i < text.size(); ++i) {
    const ushort unit = text.at(i).unicode();
    if (unit >= 0xD800 && unit <= 0xDBFF) {
      if (i + 1 >= text.size()) {
        return false;
      }
      const ushort next = text.at(i + 1).unicode();
      if (next < 0xDC00 || next > 0xDFFF) {
        return false;
      }
      ++i;
    } else if (unit >= 0xDC00 && unit <= 0xDFFF) {
      return false;
    }
  }
  return true;
}

std::optional<QString> decodeUtf16(const QByteArray &bytes, bool littleEndian) {
  const qsizetype offset = 2; // byte order mark
  const qsizetype remaining = bytes.size() - offset;
  if (remaining < 0 || remaining % 2 != 0) {
    return std::nullopt;
  }
  const qsizetype units = remaining / 2;
  std::u16string buffer(static_cast<std::size_t>(units), u'\0');
  for (qsizetype i = 0; i < units; ++i) {
    const qsizetype byteIndex = offset + i * 2;
    const auto low = static_cast<unsigned char>(bytes.at(byteIndex));
    const auto high = static_cast<unsigned char>(bytes.at(byteIndex + 1));
    const ushort unit = littleEndian ? static_cast<ushort>(low | (high << 8))
                                     : static_cast<ushort>((low << 8) | high);
    buffer.at(static_cast<std::size_t>(i)) = static_cast<char16_t>(unit);
  }
  std::optional<QString> decoded(std::in_place);
  decoded->reserve(static_cast<qsizetype>(buffer.size()));
  for (std::size_t index = 0; index < buffer.size(); ++index) {
    decoded->append(QChar(static_cast<ushort>(buffer.at(index))));
  }
  return decoded;
}

enum class SourceEncoding { Utf8, Utf16LE, Utf16BE, Latin1 };

struct DecodedContent {
  QString text;
  SourceEncoding encoding = SourceEncoding::Utf8;
  bool hasBom = false;
};

std::optional<DecodedContent> decodeContent(const QByteArray &bytes, QString *errorMessage) {
  DecodedContent result;
  QString decoded;
  if (startsWithBytes(bytes, kUtf8Bom)) {
    // A byte order mark does not make the rest valid UTF-8. Decoding invalid
    // bytes would turn them into U+FFFD and saving would write those back, so
    // such a file is refused instead of silently rewritten.
    if (!TextFileCodec::isValidUtf8(bytes.mid(3))) {
      if (errorMessage) {
        *errorMessage = QString::fromLatin1(
            "the file is not valid UTF-8 even though it starts with a UTF-8 byte "
            "order mark");
      }
      return std::nullopt;
    }
    result.encoding = SourceEncoding::Utf8;
    result.hasBom = true;
    decoded = QString::fromUtf8(bytes.mid(3));
  } else if (bytes.size() >= 4 && startsWithBytes(bytes, kUtf16LeBom) &&
             bytes.at(2) == '\0' &&
             bytes.at(3) == '\0') {
    // UTF-32LE starts like UTF-16LE; reading it as UTF-16 would leave NUL
    // characters where the text should be.
    if (errorMessage) {
      *errorMessage = QString::fromLatin1("the file is UTF-32, which cannot be edited as text");
    }
    return std::nullopt;
  } else if (startsWithBytes(bytes, kUtf16LeBom) || startsWithBytes(bytes, kUtf16BeBom)) {
    const bool littleEndian = startsWithBytes(bytes, kUtf16LeBom);
    const std::optional<QString> utf16 = decodeUtf16(bytes, littleEndian);
    if (!utf16) {
      if (errorMessage) {
        *errorMessage = QString::fromLatin1("the file is not valid UTF-16 text");
      }
      return std::nullopt;
    }
    decoded = *utf16;
    if (!hasValidSurrogates(decoded)) {
      if (errorMessage) {
        *errorMessage =
            QString::fromLatin1("the file contains an invalid UTF-16 surrogate pair");
      }
      return std::nullopt;
    }
    result.encoding = littleEndian ? SourceEncoding::Utf16LE : SourceEncoding::Utf16BE;
    result.hasBom = true;
  } else if (bytes.contains('\0')) {
    if (errorMessage) {
      *errorMessage = QString::fromLatin1("the file contains binary data");
    }
    return std::nullopt;
  } else if (TextFileCodec::isValidUtf8(bytes)) {
    result.encoding = SourceEncoding::Utf8;
    decoded = QString::fromUtf8(bytes);
  } else {
    // Not UTF-8 and no byte order mark: a single-byte legacy encoding. Latin-1
    // maps every byte, so decode()+encode() leaves an untouched byte sequence
    // exactly as it was instead of replacing invalid bytes with U+FFFD.
    result.encoding = SourceEncoding::Latin1;
    decoded = QString::fromLatin1(bytes);
  }

  if (decoded.contains(QChar(0))) {
    if (errorMessage) {
      *errorMessage = QString::fromLatin1("the file contains binary data");
    }
    return std::nullopt;
  }

  result.text = std::move(decoded);
  return result;
}

} // namespace

bool TextFileCodec::isValidUtf8(const QByteArray &data) {
  const qsizetype size = data.size();
  for (qsizetype i = 0; i < size;) {
    const auto byte = static_cast<unsigned char>(data.at(i));
    if (byte < 0x80) {
      ++i;
      continue;
    }

    int length = 0;
    unsigned int minimum = 0;
    unsigned int codepoint = 0;
    if ((byte & 0xE0) == 0xC0) {
      length = 2;
      minimum = 0x80;
      codepoint = byte & 0x1Fu;
    } else if ((byte & 0xF0) == 0xE0) {
      length = 3;
      minimum = 0x800;
      codepoint = byte & 0x0Fu;
    } else if ((byte & 0xF8) == 0xF0) {
      length = 4;
      minimum = 0x10000;
      codepoint = byte & 0x07u;
    } else {
      return false;
    }

    if (length > size - i) {
      return false;
    }
    for (int k = 1; k < length; ++k) {
      const auto continuation = static_cast<unsigned char>(data.at(i + k));
      if ((continuation & 0xC0) != 0x80) {
        return false;
      }
      codepoint = (codepoint << 6) | (continuation & 0x3Fu);
    }
    // Overlong forms, surrogates and out-of-range values are not text: they
    // would be decoded as U+FFFD and written back as different bytes.
    if (codepoint < minimum || codepoint > 0x10FFFF ||
        (codepoint >= 0xD800 && codepoint <= 0xDFFF)) {
      return false;
    }
    i += length;
  }
  return true;
}

namespace {

QString normalizeLineEndings(const QString &text) {
  QStringList lines;
  QVector<QString> endings;
  splitWithEndings(text, lines, endings);
  QString normalized;
  for (qsizetype index = 0; index < lines.size(); ++index) {
    if (index > 0) {
      normalized.append(QLatin1Char('\n'));
    }
    normalized.append(lines.at(index));
  }
  return normalized;
}

} // namespace

bool TextFileCodec::decode(const QByteArray &bytes, TextFileCodec *codec, QString *errorMessage) {
  if (!codec) {
    return false;
  }

  const std::optional<DecodedContent> content = decodeContent(bytes, errorMessage);
  if (!content) {
    return false;
  }

  TextFileCodec result;
  QStringList lines;
  QVector<QString> endings;
  splitWithEndings(content->text, lines, endings);

  QSet<QString> distinctEndings;
  for (qsizetype index = 0; index < endings.size(); ++index) {
    distinctEndings.insert(endings.at(index));
  }
  result.m_mixedEndings = distinctEndings.size() > 1;
  QString normalized;
  for (qsizetype index = 0; index < lines.size(); ++index) {
    if (index > 0) {
      normalized.append(QLatin1Char('\n'));
    }
    normalized.append(lines.at(index));
  }
  result.m_text = std::move(normalized);
  result.m_endings = endings;
  result.m_hasBom = content->hasBom;
  switch (content->encoding) {
  case SourceEncoding::Utf8:
    result.m_encoding = Encoding::Utf8;
    break;
  case SourceEncoding::Utf16LE:
    result.m_encoding = Encoding::Utf16LE;
    break;
  case SourceEncoding::Utf16BE:
    result.m_encoding = Encoding::Utf16BE;
    break;
  case SourceEncoding::Latin1:
    result.m_encoding = Encoding::Latin1;
    break;
  }
  *codec = result;
  return true;
}

QString TextFileCodec::displayText(const QByteArray &bytes) {
  const std::optional<DecodedContent> content = decodeContent(bytes, nullptr);
  if (content) {
    return normalizeLineEndings(content->text);
  }
  return QString::fromUtf8(bytes);
}

QStringList TextFileCodec::lines() const {
  return m_text.split(QLatin1Char('\n'));
}

bool TextFileCodec::isUtf8() const {
  return m_encoding == Encoding::Utf8;
}

bool TextFileCodec::hasBom() const {
  return m_hasBom;
}

QString TextFileCodec::defaultLineEnding() const {
  return m_endings.isEmpty() ? QString::fromLatin1("\n") : m_endings.first();
}

bool TextFileCodec::hasMixedLineEndings() const {
  return m_mixedEndings;
}

QString TextFileCodec::encodingName() const {
  switch (m_encoding) {
  case Encoding::Utf8:
    return QString::fromLatin1("UTF-8");
  case Encoding::Utf16LE:
    return QString::fromLatin1("UTF-16LE");
  case Encoding::Utf16BE:
    return QString::fromLatin1("UTF-16BE");
  case Encoding::Latin1:
    return QString::fromLatin1("ISO-8859-1");
  }
  return QString::fromLatin1("UTF-8");
}

bool TextFileCodec::changesEncoding(const QString &text) const {
  return m_encoding == Encoding::Latin1 && !isLatin1Representable(text);
}

QString TextFileCodec::encodedEncodingName(const QString &text) const {
  if (changesEncoding(text)) {
    return QString::fromLatin1("UTF-8");
  }
  return encodingName();
}

QByteArray TextFileCodec::encodeWith(const QString &text, Encoding encoding, bool bom) const {
  if (encoding == Encoding::Latin1 && !isLatin1Representable(text)) {
    // The buffer gained a character this file's encoding cannot hold. Writing
    // UTF-8 keeps the text instead of replacing the character with '?'.
    return text.toUtf8();
  }

  switch (encoding) {
  case Encoding::Utf8: {
    QByteArray bytes;
    if (bom) {
      appendBytes(bytes, kUtf8Bom);
    }
    bytes.append(text.toUtf8());
    return bytes;
  }
  case Encoding::Latin1:
    return text.toLatin1();
  case Encoding::Utf16LE:
  case Encoding::Utf16BE: {
    const bool littleEndian = encoding == Encoding::Utf16LE;
    QByteArray bytes;
    bytes.reserve(2 + text.size() * 2);
    if (littleEndian) {
      appendBytes(bytes, kUtf16LeBom);
    } else {
      appendBytes(bytes, kUtf16BeBom);
    }
    for (int i = 0; i < text.size(); ++i) {
      const ushort unit = text.at(i).unicode();
      if (littleEndian) {
        bytes.append(static_cast<char>(unit & 0xFF));
        bytes.append(static_cast<char>((unit >> 8) & 0xFF));
      } else {
        bytes.append(static_cast<char>((unit >> 8) & 0xFF));
        bytes.append(static_cast<char>(unit & 0xFF));
      }
    }
    return bytes;
  }
  }
  return text.toUtf8();
}

QVector<QString> TextFileCodec::resolveEndings(const QStringList &lines) const {
  QVector<QString> endings(std::max(qsizetype{0}, lines.size() - 1), defaultLineEnding());
  if (!m_mixedEndings || m_endings.isEmpty()) {
    return endings;
  }

  // A mixed file keeps every line's own ending: unchanged lines reuse the
  // ending they had, and new or rewritten lines get the file's first one, so
  // saving never rewrites endings that were not touched.
  const QStringList original = m_text.split(QLatin1Char('\n'));
  const QVector<int> match = matchLines(original, lines);
  for (int i = 0; i < endings.size(); ++i) {
    const int source = i < match.size() ? match.at(i) : -1;
    if (source >= 0 && source < m_endings.size()) {
      endings[i] = m_endings.at(source);
    }
  }

  // A line that was edited in place is not "equal" to the original, but it
  // still replaces it: at a position where an original line exists, keep that
  // line's ending. Otherwise a typo in a mixed file would rewrite the endings
  // of every line around it.
  int prefix = 0;
  while (prefix < original.size() && prefix < lines.size() &&
         original.at(prefix) == lines.at(prefix)) {
    ++prefix;
  }
  int suffix = 0;
  while (suffix < original.size() - prefix && suffix < lines.size() - prefix &&
         original.at(original.size() - 1 - suffix) == lines.at(lines.size() - 1 - suffix)) {
    ++suffix;
  }
  const int aEnd = original.size() - suffix;
  // `endings` has one entry fewer than `lines` (the last line has no ending),
  // so both the destination index and the source index have to be checked.
  for (int i = prefix; i < lines.size() - suffix && i < endings.size() && i < match.size(); ++i) {
    if (match.at(i) >= 0) {
      continue;
    }
    if (i < aEnd && i < m_endings.size()) {
      endings[i] = m_endings.at(i);
    }
  }
  return endings;
}

QByteArray TextFileCodec::encode(const QString &text) const {
  // The buffer's own endings are always LF; only the file's original shape is
  // restored here.
  const QStringList bufferLines = text.split(QLatin1Char('\n'));
  const QVector<QString> endings = resolveEndings(bufferLines);
  const QString restored = joinWithEndings(bufferLines, endings);
  return encodeWith(restored, m_encoding, m_hasBom);
}

}
