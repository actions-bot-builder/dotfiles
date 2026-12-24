#include "watchlist/view/mediaissuesdialog.h"
#include <common-qt/empty_state.h>
#include <common-qt/ui.h>
#include "app/styles.h"
#include "api/watchlistclient.h"
#include "watchlist/model/watchlistmodel.h"

#include <common-qt/widgets.h>

MediaIssuesDialog::MediaIssuesDialog(const QList<MediaIssueItem> &issues,
                                     const QStringList &ignoredAnilistShows,
                                     WatchlistClient *workspace, WatchlistModel *model,
                                     QWidget *parent)
    : QDialog(parent), m_issues(issues), m_ignoredAnilistShows(ignoredAnilistShows),
      m_client(workspace), m_model(model) {
  setObjectName(QStringLiteral("mediaIssuesDialog"));
  setWindowTitle(QStringLiteral("Daemon Media Issues"));
  resize(720, 500);
  setupUi();
  populateIssues();
}

void MediaIssuesDialog::setupUi() {
  auto *rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(14, 14, 14, 14);
  rootLayout->setSpacing(10);

  auto *header = new QLabel(QStringLiteral("Media Issues from Daemon"), this);
  CommonUi::setStyleVariant(header, CommonUi::StyleVariant::Title);
  rootLayout->addWidget(header);

  auto *desc = new QLabel(
      QStringLiteral("The watchlist daemon reported the following background check issues. "
                     "You can ignore AniList checks for shows with broken or flaky upstream metadata."),
      this);
  desc->setWordWrap(true);
  CommonUi::setStyleVariant(desc, CommonUi::StyleVariant::Muted);
  rootLayout->addWidget(desc);

  m_emptyState = new CommonUi::EmptyState(this);
  m_emptyState->setTitle(QStringLiteral("No media issues"));
  m_emptyState->setMessage(QStringLiteral("The daemon reported no background check issues."));
  m_emptyState->hide();
  rootLayout->addWidget(m_emptyState);

  m_scrollArea = new QScrollArea(this);
  m_scrollArea->setWidgetResizable(true);
  CommonUi::setStyleVariant(m_scrollArea, CommonUi::StyleVariant::Panel);

  auto *container = new QWidget(m_scrollArea);
  CommonUi::makeFlat(container);
  m_cardsLayout = new QVBoxLayout(container);
  m_cardsLayout->setContentsMargins(8, 8, 8, 8);
  m_cardsLayout->setSpacing(8);
  m_cardsLayout->setAlignment(Qt::AlignTop);

  m_scrollArea->setWidget(container);
  rootLayout->addWidget(m_scrollArea, 1);

  m_statusLabel = new QLabel(this);
  CommonUi::setStyleVariant(m_statusLabel, CommonUi::StyleVariant::Status);
  m_statusLabel->hide();
  rootLayout->addWidget(m_statusLabel);

  auto *bottomRow = new QHBoxLayout();
  m_recheckBtn = new QPushButton(QStringLiteral("Re-check anime now"), this);
  m_recheckBtn->setObjectName(QStringLiteral("mediaIssuesRecheckBtn"));
  m_recheckBtn->setIcon(CommonUi::Icons::themeIcon({QStringLiteral("view-refresh")}, QStyle::SP_BrowserReload));
  CommonUi::setStyleVariant(m_recheckBtn, CommonUi::StyleVariant::Accent);
  connect(m_recheckBtn, &QPushButton::clicked, this, [this]() {
    m_recheckBtn->setEnabled(false);
    m_statusLabel->setText(QStringLiteral("Checking anime watch orders…"));
    m_statusLabel->show();
    emit recheckRequested();
    if (m_client) {
      QPointer<MediaIssuesDialog> self(this);
      m_client->checkAnimeWatchOrders(true, [self](bool success, int updated, const QStringList &failures) {
        Q_UNUSED(updated);
        if (!self) return;
        self->m_recheckBtn->setEnabled(true);
        if (success && failures.isEmpty()) {
          self->m_statusLabel->setText(QStringLiteral("✓ All checks passed."));
          CommonUi::setStyleVariant(self->m_statusLabel, CommonUi::StyleVariant::StatusSuccess);
        } else if (!failures.isEmpty()) {
          self->m_statusLabel->setText(QStringLiteral("%1 check(s) failed.").arg(failures.size()));
          CommonUi::setStyleVariant(self->m_statusLabel, CommonUi::StyleVariant::Error);
        } else {
          self->m_statusLabel->setText(QStringLiteral("Check complete."));
        }
      });
    }
  });
  bottomRow->addWidget(m_recheckBtn);

  bottomRow->addStretch(1);

  m_closeBtn = new QPushButton(QStringLiteral("Close"), this);
  m_closeBtn->setObjectName(QStringLiteral("mediaIssuesCloseBtn"));
  connect(m_closeBtn, &QPushButton::clicked, this, &QDialog::accept);
  bottomRow->addWidget(m_closeBtn);

  rootLayout->addLayout(bottomRow);
}

void MediaIssuesDialog::populateIssues() {
  QLayoutItem *child;
  while ((child = m_cardsLayout->takeAt(0)) != nullptr) {
    if (child->widget()) {
      child->widget()->deleteLater();
    }
    delete child;
  }

  if (m_issues.isEmpty()) {
    m_scrollArea->hide();
    m_emptyState->show();
    return;
  }

  m_emptyState->hide();
  m_scrollArea->show();

  for (int i = 0; i < m_issues.size(); ++i) {
    const MediaIssueItem &issue = m_issues[i];

    auto *card = new QFrame(this);
    card->setObjectName(QStringLiteral("mediaIssueCard_%1").arg(i));
    card->setFrameShape(QFrame::NoFrame);
    CommonUi::setStyleVariant(card, CommonUi::StyleVariant::Panel);

    auto *cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(10, 8, 10, 8);
    cardLayout->setSpacing(6);

    auto *headerRow = new QHBoxLayout();
    headerRow->setContentsMargins(0, 0, 0, 0);
    headerRow->setSpacing(8);

    QString titleText = issue.showTitle;
    if (!issue.showId.isEmpty()) {
      titleText += QStringLiteral(" (%1)").arg(issue.showId);
    }
    auto *titleLabel = new QLabel(titleText, card);
    CommonUi::setTextStyle(titleLabel, CommonUi::TextStyles::SectionWide);
    headerRow->addWidget(titleLabel);

    if (!issue.service.isEmpty()) {
      auto *badge = CommonUi::createTagBadge(issue.service.toUpper(), card);
      headerRow->addWidget(badge);
    }

    headerRow->addStretch(1);

    auto *ignoreBtn = new CommonUi::SmallButton(
        issue.isIgnored ? QStringLiteral("Unignore AniList issues")
                        : QStringLiteral("Ignore AniList issues"),
        card);
    ignoreBtn->setObjectName(QStringLiteral("mediaIssueIgnoreBtn_%1").arg(i));
    ignoreBtn->setToolTip(issue.isIgnored ? QStringLiteral("Re-enable AniList checks for this show")
                                          : QStringLiteral("Ignore AniList check failures for this show"));
    if (issue.isIgnored) {
      CommonUi::setStyleVariant(ignoreBtn, CommonUi::StyleVariant::Muted);
    } else {
      CommonUi::setStyleVariant(ignoreBtn, CommonUi::StyleVariant::Accent);
    }
    connect(ignoreBtn, &QPushButton::clicked, this, [this, i]() { toggleIgnore(i); });
    headerRow->addWidget(ignoreBtn);

    cardLayout->addLayout(headerRow);

    if (!issue.errorMessage.isEmpty()) {
      auto *errView = new QPlainTextEdit(card);
      errView->setReadOnly(true);
      errView->setPlainText(issue.errorMessage);
      CommonUi::applyCodeFont(errView->document());
      errView->setMaximumHeight(72);
      CommonUi::setValidationError(errView);
      CommonUi::setTextStyle(errView,
                             {CommonUi::ColorRole::ErrorText, CommonUi::FontScale::Xs});
      cardLayout->addWidget(errView);
    }

    m_cardsLayout->addWidget(card);
  }

  QSet<QString> listedShows;
  for (const MediaIssueItem &issue : m_issues) {
    listedShows.insert((issue.showId.isEmpty() ? issue.showTitle : issue.showId).toLower());
    listedShows.insert(issue.showTitle.toLower());
  }

  QStringList otherIgnored;
  for (const QString &ignored : m_ignoredAnilistShows) {
    if (!listedShows.contains(ignored.trimmed().toLower())) {
      otherIgnored.append(ignored.trimmed());
    }
  }

  if (!otherIgnored.isEmpty()) {
    auto *sep = new QLabel(QStringLiteral("Other Shows with Ignored AniList Issues:"), this);
    CommonUi::setStyleVariant(sep, CommonUi::StyleVariant::Section);
    m_cardsLayout->addWidget(sep);

    for (const QString &ignoredIdOrTitle : otherIgnored) {
      QString displayTitle = ignoredIdOrTitle;
      if (m_model) {
        if (const MediaItem *item = m_model->showById(ignoredIdOrTitle)) {
          displayTitle = QStringLiteral("%1 (%2)").arg(item->title, item->id);
        }
      }
      auto *card = new QFrame(this);
      auto *cardLayout = new QHBoxLayout(card);
      cardLayout->setContentsMargins(10, 6, 10, 6);
      auto *lbl = new QLabel(displayTitle, card);
      CommonUi::setStyleVariant(lbl, CommonUi::StyleVariant::Muted);
      cardLayout->addWidget(lbl);
      cardLayout->addStretch(1);
      auto *unignoreBtn = new CommonUi::SmallButton(QStringLiteral("Unignore"), card);
      CommonUi::setStyleVariant(unignoreBtn, CommonUi::StyleVariant::Muted);
      connect(unignoreBtn, &QPushButton::clicked, this, [this, ignoredIdOrTitle]() {
        emit issueIgnoreToggled(ignoredIdOrTitle, false);
        populateIssues();
      });
      cardLayout->addWidget(unignoreBtn);
      m_cardsLayout->addWidget(card);
    }
  }
}

void MediaIssuesDialog::toggleIgnore(int index) {
  if (index < 0 || index >= m_issues.size()) {
    return;
  }
  MediaIssueItem &issue = m_issues[index];
  issue.isIgnored = !issue.isIgnored;
  const QString idOrTitle = issue.showId.isEmpty() ? issue.showTitle : issue.showId;
  emit issueIgnoreToggled(idOrTitle, issue.isIgnored);
  populateIssues();
}
