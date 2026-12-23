#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

namespace CommonUi {

/// Preserves a text file's encoding, BOM, and per-line endings across edits.
/// Invalid UTF-8 is decoded as Latin-1; unrepresentable edits switch the output
/// to UTF-8, reported by `encodedEncodingName()` and `changesEncoding()`.

class TextFileCodec {
public:
  /// Decodes `bytes` into LF-normalised text. Returns false for content with no
  /// text form (binary data, a malformed UTF-16 byte order mark); the reason
  /// goes to `errorMessage`.
  static bool decode(const QByteArray &bytes, TextFileCodec *codec,
                     QString *errorMessage = nullptr);

  /// Text for read-only display: decode() when the bytes have a text form,
  /// lenient UTF-8 otherwise.
  static QString displayText(const QByteArray &bytes);

  /// True when `text` is valid UTF-8 (no invalid or overlong sequences).
  static bool isValidUtf8(const QByteArray &data);

  /// The decoded text: LF endings, byte order mark stripped.
  QString text() const { return m_text; }

  /// The decoded text's lines: text().split('\n').
  QStringList lines() const;

  /// Encodes `text` (LF endings) with this file's encoding, byte order mark and
  /// line endings.
  QByteArray encode(const QString &text) const;

  /// The encoding the file was read with: "UTF-8", "UTF-16LE", "UTF-16BE" or
  /// "ISO-8859-1".
  QString encodingName() const;

  /// The encoding encode(text) would use; differs from encodingName() only when
  /// a Latin-1 file gained characters Latin-1 cannot represent.
  QString encodedEncodingName(const QString &text) const;
  bool changesEncoding(const QString &text) const;

  bool isUtf8() const;
  bool hasBom() const;
  /// The ending new lines get: the file's first one, "\n" for a file with none.
  QString defaultLineEnding() const;
  /// True when the file used more than one kind of line ending ("\n", "\r\n",
  /// or a lone "\r").
  bool hasMixedLineEndings() const;
  /// The number of line endings in the original file (i.e. lines - 1).
  int endingCount() const { return static_cast<int>(m_endings.size()); }

private:
  enum class Encoding { Utf8, Utf16LE, Utf16BE, Latin1 };

  /// The ending each line of `lines` should get when encoding.
  QVector<QString> resolveEndings(const QStringList &lines) const;
  QByteArray encodeWith(const QString &text, Encoding encoding, bool bom) const;

  QString m_text;
  QVector<QString> m_endings;
  Encoding m_encoding = Encoding::Utf8;
  bool m_hasBom = false;
  bool m_mixedEndings = false;
};

}
