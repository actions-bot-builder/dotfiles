#pragma once

#include <QByteArray>
#include <QChar>
#include <QString>
#include <QStringList>
#include <QSyntaxHighlighter>
#include <QTextCharFormat>
#include <QTextDocument>
#include <QVector>

#include <common-qt/text_file_codec.h>
#include <common-qt/theme.h>

// Diff line and syntax highlighter helpers for the file editor pane.

namespace gitgui_editor {

struct DiffLine {
  QChar marker;
  QString text;
};

inline QStringList splitLines(const QString &text) {
  QStringList lines = text.split(QLatin1Char('\n'));
  if (!lines.isEmpty() && lines.last().isEmpty()) {
    lines.removeLast();
  }
  return lines;
}

/// The disk bytes as the editor would show them: decoded with the file's own
/// encoding and normalised to LF, exactly like openFile().
inline QString diskText(const QByteArray &bytes) {
  return CommonUi::TextFileCodec::displayText(bytes);
}

/// Line diff for the overlay and the history: two context lines around the
/// changed region.
inline QList<DiffLine> changedLines(const QStringList &mine, const QStringList &theirs) {
  int prefix = 0;
  while (prefix < mine.size() && prefix < theirs.size() && mine.at(prefix) == theirs.at(prefix)) {
    ++prefix;
  }
  int suffix = 0;
  while (suffix < mine.size() - prefix && suffix < theirs.size() - prefix &&
         mine.at(mine.size() - 1 - suffix) == theirs.at(theirs.size() - 1 - suffix)) {
    ++suffix;
  }

  const QStringList a = mine.mid(prefix, mine.size() - prefix - suffix);
  const QStringList b = theirs.mid(prefix, theirs.size() - prefix - suffix);
  QList<DiffLine> changed;

  // Trimming the common ends keeps the quadratic part small for the usual
  // keystroke-sized edit; a wholesale rewrite falls back to two blocks.
  constexpr qint64 kMaxLcsCells = 250000;
  if (!a.isEmpty() && !b.isEmpty() && static_cast<qint64>(a.size()) * b.size() <= kMaxLcsCells) {
    const int width = b.size() + 1;
    QVector<int> lcs((a.size() + 1) * width, 0);
    for (int i = a.size() - 1; i >= 0; --i) {
      for (int j = b.size() - 1; j >= 0; --j) {
        const int skipMine = lcs[(i + 1) * width + j];
        const int skipTheirs = lcs[i * width + j + 1];
        lcs[i * width + j] =
            a.at(i) == b.at(j) ? lcs[(i + 1) * width + j + 1] + 1 : qMax(skipMine, skipTheirs);
      }
    }
    int i = 0;
    int j = 0;
    while (i < a.size() && j < b.size()) {
      if (a.at(i) == b.at(j)) {
        changed.append({QChar(' '), a.at(i)});
        ++i;
        ++j;
      } else if (lcs[(i + 1) * width + j] >= lcs[i * width + j + 1]) {
        changed.append({QChar('-'), a.at(i)});
        ++i;
      } else {
        changed.append({QChar('+'), b.at(j)});
        ++j;
      }
    }
    while (i < a.size()) {
      changed.append({QChar('-'), a.at(i++)});
    }
    while (j < b.size()) {
      changed.append({QChar('+'), b.at(j++)});
    }
  } else {
    for (const QString &line : a) {
      changed.append({QChar('-'), line});
    }
    for (const QString &line : b) {
      changed.append({QChar('+'), line});
    }
  }

  QList<DiffLine> lines;
  for (int i = qMax(0, prefix - 2); i < prefix; ++i) {
    lines.append({QChar(' '), mine.at(i)});
  }
  lines += changed;
  for (int i = mine.size() - suffix; i < mine.size() && i < mine.size() - suffix + 2; ++i) {
    lines.append({QChar(' '), mine.at(i)});
  }
  return lines;
}

inline QString formatDiffText(const QString &before, const QString &after, const QString &beforeHeader,
                       const QString &afterHeader) {
  const QList<DiffLine> lines = changedLines(splitLines(before), splitLines(after));
  bool anyChange = false;
  for (const DiffLine &line : lines) {
    if (line.marker != QChar(' ')) {
      anyChange = true;
      break;
    }
  }
  if (!anyChange) {
    return QStringLiteral("No text differences.\n");
  }

  QString out = QStringLiteral("--- %1\n+++ %2\n").arg(beforeHeader, afterHeader);
  for (const DiffLine &line : lines) {
    out += line.marker;
    out += line.text;
    out += QLatin1Char('\n');
  }
  return out;
}

inline QString formatExternalDiff(const QByteArray &bytes, const QString &bufferText) {
  return formatDiffText(bufferText, diskText(bytes), QStringLiteral("editor (unsaved)"),
                        QStringLiteral("file on disk"));
}

/// Green additions, red removals and dim headers in the history diff.
class DiffHighlighter : public QSyntaxHighlighter {
public:
  DiffHighlighter(QTextDocument *document, QObject *parent) : QSyntaxHighlighter(document) {
    setParent(parent);
  }

protected:
  void highlightBlock(const QString &text) override {
    if (text.isEmpty()) {
      return;
    }
    QTextCharFormat format;
    if (text.startsWith(QLatin1String("+++")) || text.startsWith(QLatin1String("---"))) {
      format.setForeground(CommonUi::themeColor(CommonUi::ColorRole::SecondaryText));
    } else if (text.startsWith(QLatin1Char('+'))) {
      format.setForeground(CommonUi::themeColor(CommonUi::ColorRole::SuccessText));
    } else if (text.startsWith(QLatin1Char('-'))) {
      format.setForeground(CommonUi::themeColor(CommonUi::ColorRole::ErrorText));
    } else {
      return;
    }
    setFormat(0, text.size(), format);
  }
};

} // namespace gitgui_editor
