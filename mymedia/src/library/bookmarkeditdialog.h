#pragma once

#include <QDialog>
#include <QString>

class QLineEdit;

/// Collects the two fields Chrome's create API needs from the user. The folder
/// is chosen by Chrome's default (Other bookmarks); moving it is Chrome's job.
class BookmarkEditDialog : public QDialog {
  Q_OBJECT
public:
  explicit BookmarkEditDialog(QWidget *parent = nullptr);

  QString url() const;
  QString title() const;

protected:
  void accept() override;

private:
  QLineEdit *m_urlEdit = nullptr;
  QLineEdit *m_titleEdit = nullptr;
  QString m_acceptedUrl;
};
