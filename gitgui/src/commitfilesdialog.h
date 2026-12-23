#pragma once

#include <QDialog>
#include <QString>
#include <QStringList>

class QListWidget;

/// Lists the file paths of one commit (or of one selection) so they can be
/// selected and copied. The list uses extended selection (Ctrl/Shift click,
/// Ctrl+A), and Ctrl+C copies the selected paths one per line.
class CommitFilesDialog final : public QDialog {
  Q_OBJECT
public:
  explicit CommitFilesDialog(const QStringList &paths, QWidget *parent = nullptr);

  /// The selected paths in list order, one per line: what Ctrl+C copies.
  QString selectedPathsText() const;

private:
  QListWidget *m_list = nullptr;
};
