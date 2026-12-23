#pragma once

#include "watchlist/watchlisttypes.h"

#include <QDialog>
#include <QList>
#include <QString>

// Dialog listing media availability or metadata issues.

class QLabel;
class QScrollArea;
class QVBoxLayout;
class QPushButton;
class WatchlistClient;
class WatchlistModel;

namespace CommonUi {
class EmptyState;
}

class MediaIssuesDialog : public QDialog {
  Q_OBJECT
public:
  MediaIssuesDialog(const QList<MediaIssueItem> &issues, const QStringList &ignoredAnilistShows,
                    WatchlistClient *workspace = nullptr,
                    WatchlistModel *model = nullptr, QWidget *parent = nullptr);

  QList<MediaIssueItem> issues() const { return m_issues; }
  QPushButton *recheckButton() const { return m_recheckBtn; }

signals:
  void issueIgnoreToggled(const QString &showIdOrTitle, bool ignored);
  void recheckRequested();

private:
  void setupUi();
  void populateIssues();
  void toggleIgnore(int index);

  QList<MediaIssueItem> m_issues;
  QStringList m_ignoredAnilistShows;
  WatchlistClient *m_client = nullptr;
  WatchlistModel *m_model = nullptr;

  QVBoxLayout *m_cardsLayout = nullptr;
  QScrollArea *m_scrollArea = nullptr;
  CommonUi::EmptyState *m_emptyState = nullptr;
  QLabel *m_statusLabel = nullptr;
  QPushButton *m_recheckBtn = nullptr;
  QPushButton *m_closeBtn = nullptr;
};
