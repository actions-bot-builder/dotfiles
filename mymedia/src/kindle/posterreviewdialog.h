#pragma once

#include <QDialog>
#include <QHash>
#include <QList>
#include <QPair>
#include <QString>

class QListWidget;
class QPushButton;

/// Books imported from the Kindle without a trusted OpenLibrary cover, so each
/// can be searched for by hand or ignored for good. A book leaves the list once
/// its cover is chosen or its id is ignored (every later import skips it).
class PosterReviewDialog : public QDialog {
  Q_OBJECT
public:
  /// `entries` pairs each flagged item id with its display title; `ignore`
  /// records the decision on the daemon.
  explicit PosterReviewDialog(const QList<QPair<QString, QString>> &entries,
                              std::function<void(const QString &id)> ignore,
                              QWidget *parent = nullptr);

signals:
  void searchRequested(const QString &id);

private:
  void refresh();
  void searchSelected();
  void ignoreSelected();

  QHash<QString, QString> m_titles;
  /// Still under review; the daemon's flags are the source, so the dialog keeps
  /// its own copy of what it was opened with.
  QStringList m_reviewIds;
  std::function<void(const QString &id)> m_ignore;
  QListWidget *m_list = nullptr;
  QPushButton *m_searchButton = nullptr;
  QPushButton *m_ignoreButton = nullptr;
};
