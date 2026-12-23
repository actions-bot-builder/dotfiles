#pragma once

#include <QDialog>
#include <QKeySequence>
#include <QPair>
#include <QString>
#include <QVector>

class QLabel;

namespace CommonUi {

/// Modal-style cheat sheet listing keyboard shortcuts: one row per entry with
/// the key in a monospace badge and its description beside it.
///
/// ShortcutMap::showHelpDialog() builds one from the map's registrations, so
/// the sheet never drifts from the shortcuts that actually work.
class ShortcutHelpDialog : public QDialog {
  Q_OBJECT
public:
  using Entry = QPair<QKeySequence, QString>;

  explicit ShortcutHelpDialog(const QVector<Entry> &entries, QWidget *parent = nullptr,
                              const QString &title = QString());

  /// Rows shown (entries with an empty description are skipped).
  int entryCount() const { return m_entryCount; }

  /// The key label of row `index`, for tests and for callers that want to
  /// decorate the sheet.
  QLabel *keyLabelAt(int index) const;

private:
  int m_entryCount = 0;
  QVector<QLabel *> m_keyLabels;
};

}