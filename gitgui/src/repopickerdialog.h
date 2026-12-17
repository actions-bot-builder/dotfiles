#pragma once

#include <QDialog>
#include <QString>
#include <QStringList>

class QListWidget;
class QPushButton;

/// Modal list of previously opened repositories, with a fallback folder picker.
class RepoPickerDialog : public QDialog {
  Q_OBJECT
public:
  explicit RepoPickerDialog(const QStringList &repositories, QWidget *parent = nullptr);

  QStringList repositories() const { return m_repositories; }
  QString selectedRepository() const;

  /// Runs the dialog. `accepted` (optional) reports whether the user confirmed.
  static QString pickRepository(const QStringList &repositories, QWidget *parent = nullptr,
                                bool *accepted = nullptr);

private slots:
  void openSelectedRepository();
  void browseForRepository();

private:
  void selectRepository(const QString &repositoryPath);

  QStringList m_repositories;
  QListWidget *m_list = nullptr;
  QPushButton *m_openButton = nullptr;
};
