#pragma once

#include <QFrame>
#include <QList>
#include <QString>

class QLabel;
class QPushButton;
class QScrollArea;
class QVBoxLayout;

namespace CommonUi {
class CodeTextEdit;
}

/// One file's part of a unified diff, with the file name kept out of the code.
struct DiffSection {
  /// The file the hunk belongs to ("old → new" for a rename).
  QString label;
  /// The hunk body: context, removed and added lines only. The `diff --git`,
  /// `index`, `---`/`+++` and `@@` lines are dropped.
  QString text;
};

namespace GitDiff {

/// Splits `rawDiff` into one section per `diff --git` header, stripping the
/// metadata that the pane's own header already says (file names, index hashes,
/// hunk ranges). A diff without a file header becomes one section labelled
/// `fallbackLabel`.
QList<DiffSection> sections(const QString &rawDiff, const QString &fallbackLabel = QString());

} // namespace GitDiff

/// Minimal diff pane: for every file a bold label above a syntax-highlighted
/// read-only view showing only the changed lines, all inside one scroll area.
///
/// The labels are widgets of their own, not text inside the editor, so the code
/// stays selectable/copyable line by line without the file names mixed in.
class DiffView : public QFrame {
  Q_OBJECT
public:
  explicit DiffView(QWidget *parent = nullptr);

  /// Shows `rawDiff`, split into one labelled section per file. Sections are
  /// materialised in small batches as the user scrolls: a commit touching
  /// thousands of files would otherwise build a text widget, a syntax
  /// highlighter and a document per file before the first paint.
  void setDiff(const QString &rawDiff, const QString &fallbackLabel = QString());
  /// Shows already-split sections (the Revert dialog builds its own label).
  void setSections(const QList<DiffSection> &sections);
  void clear();

  /// Number of sections whose widgets have been created so far. `sectionCount`
  /// reports the parsed total; this is the lazily loaded prefix.
  int materializedSectionCount() const { return m_entries.size(); }

  /// Every section's code, without the labels, joined by newlines.
  QString plainText() const;
  /// The original Git patch passed to setDiff(), including file headers and metadata.
  QString rawDiff() const { return m_rawDiff; }
  int sectionCount() const;
  QString sectionLabelAt(int index) const;
  QString sectionTextAt(int index) const;
  CommonUi::CodeTextEdit *sectionEditor(int index) const;
  /// Editor of the first section, for the window's find bar.
  CommonUi::CodeTextEdit *firstEditor() const;

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;
  void showEvent(QShowEvent *event) override;

private:
  void updateSectionHeights();
  struct Entry {
    QLabel *label = nullptr;
    CommonUi::CodeTextEdit *editor = nullptr;
  };

  void appendSection(const DiffSection &section);
  /// Creates the next batch of section widgets.
  void appendNextBatch();
  void scheduleNextBatch();
  /// Shows the footer that makes the unloaded sections reachable when the
  /// first batch is too short to give the scroll area a scrollbar.
  void updateLoadMoreButton();

  QScrollArea *m_scroll = nullptr;
  QWidget *m_content = nullptr;
  QVBoxLayout *m_layout = nullptr;
  QList<Entry> m_entries;
  QList<DiffSection> m_sections;
  QString m_rawDiff;
  int m_nextSection = 0;
  bool m_batchScheduled = false;
  QPushButton *m_loadMore = nullptr;
};
