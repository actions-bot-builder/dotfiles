#include "sidebyside_diff_view.h"

#include <common-qt/code_text_edit.h>
#include <common-qt/syntax_highlighter.h>
#include <common-qt/theme.h>
#include <common-qt/ui.h>

#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QSizePolicy>
#include <QSplitter>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextEdit>
#include <QTextFormat>
#include <QVBoxLayout>

namespace {

struct AlignedDiff {
  QStringList left;
  QStringList right;
  QList<int> removedRows;
  QList<int> addedRows;
};

AlignedDiff alignDiff(const QString &rawDiff) {
  AlignedDiff aligned;
  QStringList removed;
  QStringList added;
  const QRegularExpression hunk(
      QStringLiteral("^@@ -(\\d+)(?:,\\d+)? \\+(\\d+)(?:,\\d+)? @@"));

  const auto flushChanges = [&]() {
    const int count = qMax(removed.size(), added.size());
    for (int index = 0; index < count; ++index) {
      aligned.left.append(index < removed.size() ? removed.at(index) : QString());
      aligned.right.append(index < added.size() ? added.at(index) : QString());
      const int row = aligned.left.size() - 1;
      if (index < removed.size()) {
        aligned.removedRows.append(row);
      }
      if (index < added.size()) {
        aligned.addedRows.append(row);
      }
    }
    removed.clear();
    added.clear();
  };

  bool inHunk = false;
  for (const QString &line : rawDiff.split(QLatin1Char('\n'))) {
    if (line.startsWith(QStringLiteral("@@"))) {
      flushChanges();
      const QRegularExpressionMatch match = hunk.match(line);
      inHunk = match.hasMatch();
      continue;
    }
    if (!inHunk) {
      continue;
    }
    if (line.startsWith(QLatin1Char(' '))) {
      flushChanges();
      const QString context = line.mid(1);
      aligned.left.append(context);
      aligned.right.append(context);
    } else if (line.startsWith(QLatin1Char('-'))) {
      removed.append(line.mid(1));
    } else if (line.startsWith(QLatin1Char('+'))) {
      added.append(line.mid(1));
    } else if (!line.startsWith(QStringLiteral("\\ No newline at end of file"))) {
      flushChanges();
    }
  }
  flushChanges();
  return aligned;
}

QList<QTextEdit::ExtraSelection> lineSelections(CommonUi::CodeTextEdit *editor,
                                                 const QList<int> &rows,
                                                 const QColor &background) {
  QList<QTextEdit::ExtraSelection> selections;
  for (int row : rows) {
    const QTextBlock block = editor->document()->findBlockByNumber(row);
    if (!block.isValid()) {
      continue;
    }
    QTextEdit::ExtraSelection selection;
    selection.cursor = QTextCursor(block);
    selection.cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
    selection.format.setBackground(background);
    selection.format.setProperty(QTextFormat::FullWidthSelection, true);
    selections.append(selection);
  }
  return selections;
}

} // namespace

SideBySideDiffView::SideBySideDiffView(QWidget *parent) : QWidget(parent) {
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(6);

  m_title = new QLabel(QStringLiteral("Select a changed file"), this);
  CommonUi::setTextStyle(m_title,
                         {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Md, true});
  m_title->setTextInteractionFlags(Qt::TextSelectableByMouse);
  layout->addWidget(m_title);

  m_labels = new QWidget(this);
  auto *labelLayout = new QHBoxLayout(m_labels);
  labelLayout->setContentsMargins(0, 0, 0, 0);
  labelLayout->setSpacing(8);
  m_leftLabel = new QLabel(QStringLiteral("HEAD"), m_labels);
  m_rightLabel = new QLabel(QStringLiteral("Working tree"), m_labels);
  CommonUi::setStyleVariant(m_leftLabel, CommonUi::StyleVariant::Muted);
  CommonUi::setStyleVariant(m_rightLabel, CommonUi::StyleVariant::Muted);
  labelLayout->addWidget(m_leftLabel, 1);
  labelLayout->addWidget(m_rightLabel, 1);
  layout->addWidget(m_labels);

  m_splitter = new QSplitter(Qt::Horizontal, this);
  m_leftEditor = new CommonUi::CodeTextEdit(m_splitter);
  m_rightEditor = new CommonUi::CodeTextEdit(m_splitter);
  for (CommonUi::CodeTextEdit *editor : {m_leftEditor, m_rightEditor}) {
    editor->setReadOnly(true);
    editor->setLineNumbersVisible(false);
    editor->setWhitespaceVisible(true);
    editor->setLineWrapMode(QPlainTextEdit::NoWrap);
  }
  m_splitter->addWidget(m_leftEditor);
  m_splitter->addWidget(m_rightEditor);
  m_splitter->setStretchFactor(0, 1);
  m_splitter->setStretchFactor(1, 1);
  layout->addWidget(m_splitter, 1);

  connect(m_leftEditor->verticalScrollBar(), &QScrollBar::valueChanged, this,
          [this](int value) {
            if (m_rightEditor->verticalScrollBar()->value() != value) {
              m_rightEditor->verticalScrollBar()->setValue(value);
            }
          });
  connect(m_rightEditor->verticalScrollBar(), &QScrollBar::valueChanged, this,
          [this](int value) {
            if (m_leftEditor->verticalScrollBar()->value() != value) {
              m_leftEditor->verticalScrollBar()->setValue(value);
            }
          });
}

void SideBySideDiffView::clearHighlighters() {
  delete m_leftHighlighter;
  delete m_rightHighlighter;
  m_leftHighlighter = nullptr;
  m_rightHighlighter = nullptr;
}

void SideBySideDiffView::setDiff(const QString &rawDiff, const QString &filePath) {
  m_title->setText(filePath);
  clearHighlighters();
  const AlignedDiff aligned = alignDiff(rawDiff);
  if (aligned.left.isEmpty() && aligned.right.isEmpty()) {
    const QString message =
        rawDiff.contains(QStringLiteral("Binary files ")) ||
                rawDiff.contains(QStringLiteral("GIT binary patch"))
            ? QStringLiteral("Binary file change")
            : QStringLiteral("No textual changes");
    m_leftEditor->setPlainText(message);
    m_rightEditor->clear();
    m_removedRows.clear();
    m_addedRows.clear();
    m_alignedLineCount = 1;
    applyLineHighlighting();
    setStackedPresentation(m_stackedPresentation);
    return;
  }

  const QString left = aligned.left.join(QLatin1Char('\n'));
  const QString right = aligned.right.join(QLatin1Char('\n'));
  m_leftEditor->setPlainText(left);
  m_rightEditor->setPlainText(right);
  m_leftHighlighter = new CommonUi::SyntaxHighlighter(m_leftEditor->document());
  m_rightHighlighter = new CommonUi::SyntaxHighlighter(m_rightEditor->document());
  m_leftHighlighter->setDefinitionForFile(filePath, left);
  m_rightHighlighter->setDefinitionForFile(filePath, right);
  m_removedRows = aligned.removedRows;
  m_addedRows = aligned.addedRows;
  m_alignedLineCount = aligned.left.size();
  applyLineHighlighting();
  setStackedPresentation(m_stackedPresentation);
}

void SideBySideDiffView::setStackedPresentation(bool stacked) {
  m_stackedPresentation = stacked;
  m_title->setVisible(!stacked);
  m_labels->setVisible(!stacked);
  const Qt::ScrollBarPolicy verticalPolicy =
      stacked ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded;
  m_leftEditor->setVerticalScrollBarPolicy(verticalPolicy);
  m_rightEditor->setVerticalScrollBarPolicy(verticalPolicy);
  if (!stacked) {
    m_splitter->setMinimumHeight(0);
    m_splitter->setMaximumHeight(QWIDGETSIZE_MAX);
    setMinimumHeight(0);
    setMaximumHeight(QWIDGETSIZE_MAX);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    return;
  }

  const int editorHeight = qMax(1, m_alignedLineCount) *
                               QFontMetrics(m_leftEditor->font()).lineSpacing() +
                           8;
  const int viewHeight = editorHeight + 6;
  m_splitter->setMinimumHeight(editorHeight);
  m_splitter->setMaximumHeight(editorHeight);
  setMinimumHeight(viewHeight);
  setMaximumHeight(viewHeight);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void SideBySideDiffView::clear() {
  m_title->setText(QStringLiteral("Select a changed file"));
  m_leftEditor->clear();
  m_rightEditor->clear();
  clearHighlighters();
  m_removedRows.clear();
  m_addedRows.clear();
  m_alignedLineCount = 0;
  applyLineHighlighting();
  setStackedPresentation(m_stackedPresentation);
}

QString SideBySideDiffView::leftText() const {
  return m_leftEditor->toPlainText();
}

QString SideBySideDiffView::rightText() const {
  return m_rightEditor->toPlainText();
}

void SideBySideDiffView::applyLineHighlighting() {
  QColor removed = CommonUi::themeColor(CommonUi::ColorRole::Error);
  removed.setAlpha(48);
  QColor added = CommonUi::themeColor(CommonUi::ColorRole::Success);
  added.setAlpha(48);
  m_leftEditor->setExtraSelections(lineSelections(m_leftEditor, m_removedRows, removed));
  m_rightEditor->setExtraSelections(lineSelections(m_rightEditor, m_addedRows, added));
}
