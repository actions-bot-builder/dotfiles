#include "diffview.h"
#include <common-qt/prelude.h>
#include <common-qt/ui.h>
#include <common-qt/code.h>

#include <common-qt/widgets.h>

#include <QEvent>
#include <QtMath>

namespace {

/// Widgets created per lazy step. Small enough that one step never stalls the
/// event loop for long on a huge commit, large enough that an ordinary diff
/// (a handful of files) is fully built in the first step.
constexpr int kSectionBatchSize = 20;
/// Start loading the next batch this close to the bottom, so scrolling feels
/// continuous instead of stopping at the last created file.
constexpr int kPrefetchMargin = 200;

/// "diff --git a/path b/path". The separator is looked for from the right, so a
/// path containing " b/" still splits at the real boundary.
const QRegularExpression &fileHeaderRegex() {
  static const QRegularExpression regex(QStringLiteral("^diff --git a/(.*) b/(.*)$"));
  return regex;
}

QString stripPathPrefix(QString path) {
  if (path.startsWith(QStringLiteral("a/")) || path.startsWith(QStringLiteral("b/"))) {
    path.remove(0, 2);
  }
  return path;
}

/// The header line already prints both sides; a bare label is enough.
QString labelForHeader(const QString &from, const QString &to, const QString &fallback) {
  if (to == QStringLiteral("/dev/null")) {
    return from.isEmpty() ? fallback : from;
  }
  if (from == QStringLiteral("/dev/null") || from.isEmpty()) {
    return to.isEmpty() ? fallback : to;
  }
  if (from == to) {
    return to;
  }
  return QStringLiteral("%1 → %2").arg(from, to);
}

bool isMetadataLine(const QString &line) {
  return line.startsWith(QStringLiteral("index ")) ||
         line.startsWith(QStringLiteral("new file mode ")) ||
         line.startsWith(QStringLiteral("deleted file mode ")) ||
         line.startsWith(QStringLiteral("old mode ")) ||
         line.startsWith(QStringLiteral("new mode ")) ||
         line.startsWith(QStringLiteral("similarity index ")) ||
         line.startsWith(QStringLiteral("dissimilarity index ")) ||
         // The header's two names already say this, and the label shows them.
         line.startsWith(QStringLiteral("rename from ")) ||
         line.startsWith(QStringLiteral("rename to ")) ||
         line.startsWith(QStringLiteral("copy from ")) ||
         line.startsWith(QStringLiteral("copy to "));
}

/// Height `text` needs when wrapped to `width`.
///
/// QPlainTextDocumentLayout only reports the blocks it has already laid out, so
/// its documentSize() is a placeholder until the view has painted — measuring it
/// right after setPlainText() gave every section a one-line height, which showed
/// only the tail of the last line. A plain QTextDocument wraps with the same
/// engine and reports the full height immediately.
int wrappedTextHeight(const CommonUi::CodeTextEdit *editor, int width) {
  QTextDocument document;
  // Match the editor's document margin: QPlainTextEdit wraps inside that
  // margin and includes it in its content height, so measuring with zero
  // margin reports fewer wrapped lines than the editor draws and clips the
  // bottom of short diffs.
  document.setDocumentMargin(editor->document()->documentMargin());
  document.setDefaultFont(editor->font());
  document.setPlainText(editor->toPlainText());
  document.setTextWidth(qMax(1, width));
  return qCeil(document.size().height());
}

void updateEditorHeight(CommonUi::CodeTextEdit *editor) {
  const int frame = editor->frameWidth();
  int width = editor->viewport()->width();
  if (width <= 1) {
    width = editor->width() - 2 * frame;
  }
  if (width <= 1) {
    // Not laid out yet; the resize event that gives it a width sizes it then.
    return;
  }
  const int height = wrappedTextHeight(editor, width) + 2 * frame + 2;
  if (editor->height() != height) {
    editor->setFixedHeight(height);
  }
}

} // namespace

namespace GitDiff {

QList<DiffSection> sections(const QString &rawDiff, const QString &fallbackLabel) {
  QList<DiffSection> result;
  DiffSection current;
  current.label = fallbackLabel;
  QStringList currentLines;
  bool inHunk = false;
  bool started = false;

  const auto flush = [&]() {
    if (started || !currentLines.isEmpty()) {
      current.text = currentLines.join(QLatin1Char('\n'));
      result.append(current);
    }
    current = DiffSection{};
    current.label = fallbackLabel;
    currentLines.clear();
    started = false;
  };

  QString text = rawDiff;
  if (text.endsWith(QLatin1Char('\n'))) {
    text.chop(1);
  }

  const QStringList lines = text.split(QLatin1Char('\n'));
  for (const QString &line : lines) {
    if (line.startsWith(QStringLiteral("diff --git "))) {
      flush();
      started = true;
      const QRegularExpressionMatch match = fileHeaderRegex().match(line);
      if (match.hasMatch()) {
        const QString fromPath = stripPathPrefix(match.captured(1));
        const QString toPath = stripPathPrefix(match.captured(2));
        current.label = labelForHeader(fromPath, toPath, fallbackLabel);
      }
      inHunk = false;
      continue;
    }

    if (!inHunk) {
      if (line.startsWith(QStringLiteral("@@"))) {
        inHunk = true;
        continue;
      }
      if (line.startsWith(QStringLiteral("--- ")) || line.startsWith(QStringLiteral("+++ "))) {
        continue;
      }
      if (isMetadataLine(line)) {
        continue;
      }
      // Binary changes have no hunks to show, so keep git's own notice.
      if (!line.startsWith(QStringLiteral("Binary files ")) &&
          !line.startsWith(QStringLiteral("GIT binary patch"))) {
        continue;
      }
    } else if (line.startsWith(QStringLiteral("@@"))) {
      continue;
    }

    currentLines.append(line);
  }
  flush();
  return result;
}

} // namespace GitDiff

DiffView::DiffView(QWidget *parent) : QFrame(parent) {
  setObjectName(QStringLiteral("diffView"));
  CommonUi::setStyleVariant(this, CommonUi::StyleVariant::Panel);

  m_scroll = new QScrollArea(this);
  m_scroll->setFrameShape(QFrame::NoFrame);
  m_scroll->setWidgetResizable(true);
  m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  CommonUi::makeFlat(m_scroll);

  m_content = new QWidget(m_scroll);
  m_content->setObjectName(QStringLiteral("diffSectionBody"));
  m_layout = new QVBoxLayout(m_content);
  m_layout->setContentsMargins(6, 6, 6, 6);
  m_layout->setSpacing(10);
  m_layout->addStretch(1);
  m_scroll->setWidget(m_content);

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->addWidget(m_scroll, 1);

  // Sits after the last materialised section. It is the way to reach the rest
  // when the first batch does not fill the viewport (and so has no scrollbar),
  // and it remains a visible count of what has not been built yet.
  m_loadMore = new CommonUi::SmallButton(m_content);
  m_loadMore->setObjectName(QStringLiteral("diffLoadMore"));
  connect(m_loadMore, &QPushButton::clicked, this, &DiffView::appendNextBatch);
  m_layout->insertWidget(m_layout->count() - 1, m_loadMore);
  m_loadMore->hide();

  QScrollBar *bar = m_scroll->verticalScrollBar();
  connect(bar, &QScrollBar::valueChanged, this, &DiffView::scheduleNextBatch);
}

void DiffView::updateSectionHeights() {
  for (const Entry &entry : m_entries) {
    updateEditorHeight(entry.editor);
  }
}

bool DiffView::eventFilter(QObject *watched, QEvent *event) {
  if (event->type() == QEvent::Resize) {
    if (auto *editor = qobject_cast<CommonUi::CodeTextEdit *>(watched)) {
      // The editor's width settles after the layout gives it its geometry; a
      // section re-wraps whenever the pane changes width.
      QTimer::singleShot(0, editor, [editor]() { updateEditorHeight(editor); });
    }
  }
  return QFrame::eventFilter(watched, event);
}

void DiffView::resizeEvent(QResizeEvent *event) {
  QFrame::resizeEvent(event);
  // The pane's width decides how each section wraps, and the editors are laid
  // out after this event, so measure them on the next event-loop turn.
  QTimer::singleShot(0, this, [this]() { updateSectionHeights(); });
}

void DiffView::showEvent(QShowEvent *event) {
  QFrame::showEvent(event);
  QTimer::singleShot(0, this, [this]() { updateSectionHeights(); });
}

void DiffView::clear() {
  for (const Entry &entry : m_entries) {
    delete entry.label;
    delete entry.editor;
  }
  m_entries.clear();
  m_sections.clear();
  m_rawDiff.clear();
  m_nextSection = 0;
  if (m_loadMore) {
    m_loadMore->hide();
  }
}

void DiffView::setDiff(const QString &rawDiff, const QString &fallbackLabel) {
  QList<DiffSection> parsed = GitDiff::sections(rawDiff, fallbackLabel);
  if (parsed.isEmpty()) {
    DiffSection section;
    section.label = fallbackLabel;
    section.text = rawDiff;
    parsed.append(section);
  }
  setSections(parsed);
  m_rawDiff = rawDiff;
}

void DiffView::setSections(const QList<DiffSection> &sections) {
  clear();
  m_sections = sections;
  if (m_sections.isEmpty()) {
    return;
  }
  // Always render the first batch synchronously: the pane has to show its
  // content on the same turn as the selection, but never thousands of widgets.
  const int firstEnd = qMin(kSectionBatchSize, m_sections.size());
  for (; m_nextSection < firstEnd; ++m_nextSection) {
    appendSection(m_sections.at(m_nextSection));
  }
  updateLoadMoreButton();
}

void DiffView::scheduleNextBatch() {
  if (m_nextSection >= m_sections.size() || m_batchScheduled) {
    return;
  }
  QScrollBar *bar = m_scroll->verticalScrollBar();
  const bool nearBottom = bar->maximum() > 0 && bar->value() >= bar->maximum() - kPrefetchMargin;
  if (!nearBottom) {
    return;
  }
  // Build the next batch on a later event-loop turn: the current scroll event
  // still returns to the window, which repaints before the new widgets land.
  m_batchScheduled = true;
  QTimer::singleShot(0, this, [this]() {
    m_batchScheduled = false;
    appendNextBatch();
  });
}

void DiffView::appendNextBatch() {
  if (m_nextSection >= m_sections.size()) {
    return;
  }
  const int end = qMin(m_nextSection + kSectionBatchSize, m_sections.size());
  for (; m_nextSection < end; ++m_nextSection) {
    appendSection(m_sections.at(m_nextSection));
  }
  updateLoadMoreButton();
}

void DiffView::updateLoadMoreButton() {
  if (!m_loadMore) {
    return;
  }
  const int remaining = m_sections.size() - m_nextSection;
  if (remaining <= 0) {
    m_loadMore->hide();
    return;
  }
  m_loadMore->setText(
      QStringLiteral("Show more files (%1 remaining)").arg(remaining));
  m_loadMore->show();
}

void DiffView::appendSection(const DiffSection &section) {
  Entry entry;

  entry.label = new QLabel(section.label, m_content);
  entry.label->setObjectName(QStringLiteral("diffSectionLabel"));
  entry.label->setTextFormat(Qt::PlainText);
  entry.label->setToolTip(section.label);
  entry.label->setTextInteractionFlags(Qt::TextSelectableByMouse);
  entry.label->setWordWrap(true);
  entry.label->setContentsMargins(CommonUi::Spacing::Xxs, CommonUi::Spacing::Xxs,
                                  CommonUi::Spacing::Xxs, CommonUi::Spacing::Xxs);
  CommonUi::setTextStyle(entry.label, CommonUi::TextStyles::Section);
  entry.label->setVisible(!section.label.isEmpty());
  m_layout->insertWidget(m_layout->count() - 1, entry.label);

  entry.editor = new CommonUi::CodeTextEdit(m_content);
  entry.editor->setObjectName(QStringLiteral("diffSectionText"));
  entry.editor->setReadOnly(true);
  entry.editor->setLineWrapMode(QPlainTextEdit::WidgetWidth);
  entry.editor->setFrameShape(QFrame::NoFrame);
  entry.editor->setLineNumbersVisible(false);
  entry.editor->setWhitespaceVisible(true);
  entry.editor->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  entry.editor->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  entry.editor->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
  CommonUi::makeFlat(entry.editor);
  CommonUi::applyCodeFont(entry.editor, CommonUi::kCodeFontPixelSize);
  // The diff definition colours added lines green and removed lines red.
  auto *highlighter = new CommonUi::SyntaxHighlighter(entry.editor->document(),
                                                      QStringLiteral("Diff"));
  Q_UNUSED(highlighter);
  entry.editor->setPlainText(section.text);
  entry.editor->installEventFilter(this);
  m_entries.append(entry);
  m_layout->insertWidget(m_layout->count() - 1, entry.editor);
  // The editor has no width until the layout runs, so measure once it has one.
  QTimer::singleShot(0, entry.editor,
                     [editor = entry.editor]() { updateEditorHeight(editor); });
}

QString DiffView::plainText() const {
  // Every parsed section, not only the materialised prefix: copying a huge
  // commit's diff must not depend on how far the user scrolled.
  QStringList chunks;
  chunks.reserve(m_sections.size());
  for (const DiffSection &section : m_sections) {
    chunks.append(section.text);
  }
  return chunks.join(QLatin1Char('\n'));
}

int DiffView::sectionCount() const {
  return m_sections.size();
}

QString DiffView::sectionLabelAt(int index) const {
  return index >= 0 && index < m_sections.size() ? m_sections.at(index).label : QString();
}

QString DiffView::sectionTextAt(int index) const {
  return index >= 0 && index < m_sections.size() ? m_sections.at(index).text : QString();
}

CommonUi::CodeTextEdit *DiffView::sectionEditor(int index) const {
  return index >= 0 && index < m_entries.size() ? m_entries.at(index).editor : nullptr;
}

CommonUi::CodeTextEdit *DiffView::firstEditor() const {
  return m_entries.isEmpty() ? nullptr : m_entries.first().editor;
}
