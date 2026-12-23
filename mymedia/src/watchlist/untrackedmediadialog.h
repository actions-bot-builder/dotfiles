#pragma once

#include "watchlist/watchlisttypes.h"

#include <QDialog>
#include <QStringList>

#include <functional>

class QLabel;
class QListWidget;
class QPushButton;
class QTimer;
class WatchlistClient;

/// The media folders under the marked roots that no added title claims. Each row
/// can be ignored (the host remembers it) or turned into a watchlist entry
/// through the host's own add dialog; the list follows the model live, so a
/// title added there drops out of the list by itself.
class UntrackedMediaDialog : public QDialog {
  Q_OBJECT
public:
  using AddRequest = std::function<void(const QString &query)>;

  UntrackedMediaDialog(WatchlistClient *workspace,
                       const QStringList &ignoredPaths, QWidget *parent = nullptr);

  void setAddHandler(AddRequest handler);

  int entryCount() const { return m_entries.size(); }
  QListWidget *listWidget() const { return m_list; }
  QStringList ignoredPaths() const { return m_ignored; }
  UntrackedMediaEntry currentEntry() const;

  void refresh();

signals:
  void ignoredPathsChanged(const QStringList &paths);

protected:
  void keyPressEvent(QKeyEvent *event) override;

private:
  void ignoreCurrent();
  void addCurrent();
  void updateButtons();
  void applyEntries(const QList<UntrackedMediaEntry> &entries);

  WatchlistClient *m_client = nullptr;
  QStringList m_ignored;
  QList<UntrackedMediaEntry> m_entries;
  AddRequest m_addHandler;

  QListWidget *m_list = nullptr;
  QLabel *m_summary = nullptr;
  QPushButton *m_addButton = nullptr;
  QPushButton *m_ignoreButton = nullptr;
  QTimer *m_refreshTimer = nullptr;
  quint64 m_request = 0;
};
