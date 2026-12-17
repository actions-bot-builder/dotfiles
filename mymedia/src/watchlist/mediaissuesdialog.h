#pragma once

#include "core/config.h"
#include <QDialog>
#include <QList>
#include <QString>

class QLabel;
class QScrollArea;
class QVBoxLayout;
class QPushButton;
class WatchlistClient;
class WatchlistModel;

namespace CommonUi {
class EmptyState;
}

struct MediaIssueItem {
  QString showTitle;
  QString showId;
  QString service;
  QString errorMessage;
  bool isIgnored = false;
};

class MediaIssuesDialog : public QDialog {
  Q_OBJECT
public:
  MediaIssuesDialog(const QList<MediaIssueItem> &issues, Config *config,
                    WatchlistClient *client = nullptr, WatchlistModel *model = nullptr,
                    QWidget *parent = nullptr);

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
  Config *m_config = nullptr;
  WatchlistClient *m_client = nullptr;
  WatchlistModel *m_model = nullptr;

  QVBoxLayout *m_cardsLayout = nullptr;
  QScrollArea *m_scrollArea = nullptr;
  CommonUi::EmptyState *m_emptyState = nullptr;
  QLabel *m_statusLabel = nullptr;
  QPushButton *m_recheckBtn = nullptr;
  QPushButton *m_closeBtn = nullptr;
};
