// SPDX-License-Identifier: GPL-3.0-or-later
// Bottom-right protection badge overlaid on Dolphin's main file views.
#ifndef PROTECTIONBADGE_H
#define PROTECTIONBADGE_H

#include <QHash>
#include <QIcon>
#include <QPointer>
#include <QUrl>
#include <QWidget>

#include <functional>

#include "protectedfolders.h"

class QEvent;
class QPainter;
class QPaintEvent;

/**
 * @brief Transparent 64px badge painted at 40% opacity over a Dolphin view.
 */
class ProtectionBadgeWidget : public QWidget {
  Q_OBJECT

public:
  static constexpr int kSize = 64;
  static constexpr qreal kOpacity = 0.4;

  explicit ProtectionBadgeWidget(QWidget *parent = nullptr);

protected:
  void paintEvent(QPaintEvent *event) override;

private:
  void paintFallbackIcon(QPainter &painter);

  QIcon m_icon;
  bool m_hasThemeIcon = false;
};

/**
 * @brief Keeps the protection badge in sync with Dolphin's views and status.
 */
class ProtectionBadgeController : public QObject {
  Q_OBJECT

public:
  using StatusLoader = std::function<ProtectionStatus()>;
  using UrlResolver = std::function<QUrl(const QWidget *)>;
  static constexpr int kMargin = 16;

  explicit ProtectionBadgeController(QObject *parent = nullptr,
                                     StatusLoader statusLoader = {},
                                     UrlResolver urlResolver = {});
  ~ProtectionBadgeController() override;

  void watchView(QWidget *view);
  void refreshStatus();
  QWidget *badgeForView(QWidget *view) const;
  const ProtectionStatus &status() const { return m_status; }

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private Q_SLOTS:
  void handleViewUrlChanged(const QUrl &url);

private:
  struct ViewEntry {
    QPointer<QWidget> view;
    QPointer<ProtectionBadgeWidget> badge;
    QUrl fallbackUrl;
  };

  void discoverViews();
  void scheduleDiscovery();
  void updateView(QWidget *view);
  void positionBadge(const ViewEntry &entry);
  void repositionBadge(QWidget *view);
  void refreshStatusIfNeeded();
  QUrl resolveUrl(const QWidget *view) const;
  bool isProtectedUrl(const QUrl &url) const;

  StatusLoader m_statusLoader;
  UrlResolver m_urlResolver;
  ProtectionStatus m_status;
  bool m_statusLoaded = false;
  uint m_seenRevision = 0;
  bool m_discoveryScheduled = false;
  QHash<QWidget *, ViewEntry> m_views;
};

#endif // PROTECTIONBADGE_H
