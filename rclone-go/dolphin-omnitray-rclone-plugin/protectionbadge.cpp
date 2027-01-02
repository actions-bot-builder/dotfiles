// SPDX-License-Identifier: GPL-3.0-or-later
#include "protectionbadge.h"

#include <QApplication>
#include <QChildEvent>
#include <QCoreApplication>
#include <QDynamicPropertyChangeEvent>
#include <QEvent>
#include <QIcon>
#include <QLinearGradient>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QTimer>

#include <dlfcn.h>

#include <utility>

namespace {

using DolphinViewUrlFn = QUrl (*)(const QWidget *);

QUrl resolveDolphinViewUrl(const QWidget *view) {
  if (view == nullptr) {
    return {};
  }
  // DolphinView is private to libdolphinprivate, but its url() const method is
  // exported and stable for the installed Dolphin ABI. The Itanium C++ ABI
  // passes QUrl's hidden return slot first, matching this function pointer.
  static const DolphinViewUrlFn urlFn = []() {
    return reinterpret_cast<DolphinViewUrlFn>(
        dlsym(RTLD_DEFAULT, "_ZNK11DolphinView3urlEv"));
  }();
  return urlFn != nullptr ? urlFn(view) : QUrl();
}

bool isDolphinView(const QWidget *widget) {
  return widget != nullptr && widget->inherits("DolphinView");
}

} // namespace

ProtectionBadgeWidget::ProtectionBadgeWidget(QWidget *parent)
    : QWidget(parent) {
  setObjectName(QStringLiteral("omnitrayProtectionBadge"));
  setFixedSize(kSize, kSize);
  setAttribute(Qt::WA_TransparentForMouseEvents, true);
  setAttribute(Qt::WA_NoSystemBackground, true);
  setAutoFillBackground(false);
  setFocusPolicy(Qt::NoFocus);
  // Always use fallback icon for consistent 40% opacity rendering.
  m_hasThemeIcon = false;
}

void ProtectionBadgeWidget::paintEvent(QPaintEvent *event) {
  Q_UNUSED(event)
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

  if (m_hasThemeIcon && !m_icon.isNull()) {
    const QPixmap pixmap =
        m_icon.pixmap(QSize(kSize, kSize), devicePixelRatioF());
    if (!pixmap.isNull()) {
      painter.setOpacity(kOpacity);
      painter.drawPixmap(QRect(0, 0, kSize, kSize), pixmap);
      return;
    }
  }
  paintFallbackIcon(painter);
}

void ProtectionBadgeWidget::paintFallbackIcon(QPainter &painter) {
  painter.setOpacity(kOpacity);
  QPainterPath shield;
  shield.moveTo(32, 4);
  shield.cubicTo(40, 9, 48, 11, 56, 12);
  shield.lineTo(56, 30);
  shield.cubicTo(56, 44, 46, 54, 32, 60);
  shield.cubicTo(18, 54, 8, 44, 8, 30);
  shield.lineTo(8, 12);
  shield.cubicTo(16, 11, 24, 9, 32, 4);
  shield.closeSubpath();

  QLinearGradient gradient(0, 4, 0, 60);
  gradient.setColorAt(0.0, QColor(QStringLiteral("#80df4d")));
  gradient.setColorAt(1.0, QColor(QStringLiteral("#2f8f0b")));
  painter.fillPath(shield, gradient);

  QPen pen(Qt::white, 5.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
  painter.setPen(pen);
  painter.setBrush(Qt::NoBrush);
  QPainterPath check;
  check.moveTo(19, 32);
  check.lineTo(28.5, 41.5);
  check.lineTo(45, 22);
  painter.drawPath(check);
}

ProtectionBadgeController::ProtectionBadgeController(
    QObject *parent, StatusLoader statusLoader, UrlResolver urlResolver)
    : QObject(parent),
      m_statusLoader(std::move(statusLoader)),
      m_urlResolver(std::move(urlResolver)) {
  if (!m_statusLoader) {
    m_statusLoader = []() { return ProtectedFolders::loadStatus(); };
  }
  if (!m_urlResolver) {
    m_urlResolver = resolveDolphinViewUrl;
  }
  if (auto *app = QCoreApplication::instance()) {
    m_seenRevision =
        app->property(ProtectedFolders::kStatusRevisionProperty).toUInt();
    app->installEventFilter(this);
  }
  scheduleDiscovery();
}

ProtectionBadgeController::~ProtectionBadgeController() {
  if (auto *app = QCoreApplication::instance()) {
    app->removeEventFilter(this);
  }
  const auto views = m_views;
  for (const ViewEntry &entry : views) {
    if (entry.view != nullptr) {
      entry.view->removeEventFilter(this);
    }
    delete entry.badge.data();
  }
}

void ProtectionBadgeController::watchView(QWidget *view) {
  if (view == nullptr || m_views.contains(view)) {
    return;
  }

  ViewEntry entry;
  entry.view = view;
  entry.badge = new ProtectionBadgeWidget(view);
  entry.badge->hide();
  entry.fallbackUrl = resolveUrl(view);
  m_views.insert(view, entry);

  view->installEventFilter(this);
  if (view->metaObject()->indexOfSignal("urlChanged(QUrl)") >= 0) {
    QObject::connect(view, SIGNAL(urlChanged(QUrl)), this,
                     SLOT(handleViewUrlChanged(QUrl)));
  }
  QObject::connect(view, &QObject::destroyed, this,
                   [this, view]() { m_views.remove(view); });

  if (!m_statusLoaded) {
    refreshStatus();
  } else {
    refreshStatusIfNeeded();
  }
  updateView(view);
}

QWidget *ProtectionBadgeController::badgeForView(QWidget *view) const {
  const auto it = m_views.constFind(view);
  if (it == m_views.constEnd()) {
    return nullptr;
  }
  return it->badge.data();
}

void ProtectionBadgeController::refreshStatus() {
  m_status = m_statusLoader ? m_statusLoader() : ProtectionStatus();
  m_statusLoaded = true;
  if (auto *app = QCoreApplication::instance()) {
    m_seenRevision =
        app->property(ProtectedFolders::kStatusRevisionProperty).toUInt();
  }
  for (auto it = m_views.begin(); it != m_views.end(); ++it) {
    if (it->view != nullptr) {
      updateView(it->view);
    }
  }
}

void ProtectionBadgeController::refreshStatusIfNeeded() {
  auto *app = QCoreApplication::instance();
  const uint revision = app != nullptr
                            ? app->property(ProtectedFolders::kStatusRevisionProperty)
                                  .toUInt()
                            : 0;
  if (!m_statusLoaded || revision != m_seenRevision) {
    refreshStatus();
  }
}

void ProtectionBadgeController::discoverViews() {
  const auto widgets = QApplication::allWidgets();
  for (QWidget *widget : widgets) {
    if (isDolphinView(widget)) {
      watchView(widget);
    }
  }
}

void ProtectionBadgeController::scheduleDiscovery() {
  if (m_discoveryScheduled) {
    return;
  }
  m_discoveryScheduled = true;
  QTimer::singleShot(0, this, [this]() {
    m_discoveryScheduled = false;
    discoverViews();
  });
}

void ProtectionBadgeController::updateView(QWidget *view) {
  auto it = m_views.find(view);
  if (it == m_views.end()) {
    return;
  }
  ViewEntry &entry = it.value();
  if (entry.badge == nullptr) {
    return;
  }

  QUrl url = resolveUrl(view);
  if (!url.isValid()) {
    url = entry.fallbackUrl;
  } else {
    entry.fallbackUrl = url;
  }

  const bool showBadge = isProtectedUrl(url);
  entry.badge->setVisible(showBadge);
  if (showBadge) {
    positionBadge(entry);
    entry.badge->raise();
  }
}

void ProtectionBadgeController::repositionBadge(QWidget *view) {
  const auto it = m_views.constFind(view);
  if (it == m_views.constEnd() || it->badge == nullptr ||
      it->badge->isHidden()) {
    return;
  }
  positionBadge(*it);
  it->badge->raise();
}

void ProtectionBadgeController::positionBadge(const ViewEntry &entry) {
  if (entry.view == nullptr || entry.badge == nullptr) {
    return;
  }
  const QSize viewSize = entry.view->size();
  const int x =
      qMax(0, viewSize.width() - ProtectionBadgeWidget::kSize - kMargin);
  const int y =
      qMax(0, viewSize.height() - ProtectionBadgeWidget::kSize - kMargin);
  entry.badge->move(x, y);
}

void ProtectionBadgeController::handleViewUrlChanged(const QUrl &url) {
  auto *view = qobject_cast<QWidget *>(sender());
  if (view == nullptr) {
    return;
  }
  auto it = m_views.find(view);
  if (it == m_views.end()) {
    return;
  }
  if (url.isValid()) {
    it->fallbackUrl = url;
  }
  updateView(view);
}

QUrl ProtectionBadgeController::resolveUrl(const QWidget *view) const {
  return m_urlResolver ? m_urlResolver(view) : QUrl();
}

bool ProtectionBadgeController::isProtectedUrl(const QUrl &url) const {
  return m_statusLoaded && url.isLocalFile() &&
         ProtectedFolders::isProtectedPath(m_status, url.toLocalFile());
}

bool ProtectionBadgeController::eventFilter(QObject *watched, QEvent *event) {
  if (!m_views.isEmpty()) {
    refreshStatusIfNeeded();
  }

  switch (event->type()) {
  case QEvent::DynamicPropertyChange:
    if (watched == QCoreApplication::instance()) {
      auto *propertyEvent = static_cast<QDynamicPropertyChangeEvent *>(event);
      if (propertyEvent->propertyName() ==
          QByteArray(ProtectedFolders::kStatusRevisionProperty)) {
        refreshStatusIfNeeded();
      }
    }
    break;
  case QEvent::ChildAdded: {
    auto *childEvent = static_cast<QChildEvent *>(event);
    if (auto *child = qobject_cast<QWidget *>(childEvent->child())) {
      if (isDolphinView(child)) {
        watchView(child);
      }
    }
    auto *widget = qobject_cast<QWidget *>(watched);
    if (widget != nullptr && m_views.contains(widget)) {
      repositionBadge(widget);
    }
    if (widget != nullptr &&
        (isDolphinView(widget) ||
         widget->inherits("DolphinViewContainer"))) {
      scheduleDiscovery();
    }
    break;
  }
  case QEvent::Show:
  case QEvent::Polish:
  case QEvent::ParentChange: {
    auto *widget = qobject_cast<QWidget *>(watched);
    if (widget != nullptr) {
      if (isDolphinView(widget)) {
        watchView(widget);
        updateView(widget);
      } else if (m_views.contains(widget)) {
        updateView(widget);
      }
      if (isDolphinView(widget) ||
          widget->inherits("DolphinViewContainer") ||
          widget->inherits("DolphinTabPage") ||
          widget->inherits("DolphinMainWindow")) {
        scheduleDiscovery();
      }
    }
    break;
  }
  case QEvent::Resize:
  case QEvent::Move:
  case QEvent::LayoutRequest:
    if (auto *widget = qobject_cast<QWidget *>(watched)) {
      repositionBadge(widget);
    }
    break;
  case QEvent::WindowActivate:
  case QEvent::ApplicationActivate:
    if (!m_views.isEmpty()) {
      refreshStatus();
    }
    break;
  default:
    break;
  }

  return QObject::eventFilter(watched, event);
}
