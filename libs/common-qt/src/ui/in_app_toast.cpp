#include <common-qt/in_app_toast.h>

#include <common-qt/design_tokens.h>
#include <common-qt/theme.h>

#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QList>
#include <QPainter>
#include <QPainterPath>
#include <QThread>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>

#include "style/style_private.h"
#include "style/generated_theme_roles.h"

namespace CommonUi {

namespace {
constexpr int kToastMargin = ThemeCore::ContractToastMarginPx;
constexpr int kMinimumToastWidth = ThemeCore::ContractToastMinWidthPx;
constexpr int kMaximumToastWidth = ThemeCore::ContractToastMaxWidthPx;
constexpr int kDefaultDurationMs = ThemeCore::ContractToastDefaultDurationMs;
constexpr int kMaximumDurationMs = 60000;
constexpr int kToastStackSpacing = ThemeCore::ContractToastStackSpacingPx;
quint64 g_nextToastOrder = 0;

QColor accentColor(ToastSeverity severity) {
  switch (severity) {
  case ToastSeverity::Success:
    return themeColor(ColorRole::SuccessText);
  case ToastSeverity::Warning:
    return themeColor(ColorRole::WarningBorder);
  case ToastSeverity::Error:
    return themeColor(ColorRole::Error);
  case ToastSeverity::Neutral:
    return themeColor(ColorRole::Accent);
  }
  return themeColor(ColorRole::Accent);
}

QString severityGlyph(ToastSeverity severity) {
  switch (severity) {
  case ToastSeverity::Success:
    return QStringLiteral("✓");
  case ToastSeverity::Warning:
    return QStringLiteral("⚠︎");
  case ToastSeverity::Error:
    return QStringLiteral("✕");
  case ToastSeverity::Neutral:
    return QString();
  }
  return QString();
}
} // namespace

InAppToast *InAppToast::post(QWidget *host, const QString &title, const QString &message,
                             int durationMs) {
  if (!host || (title.trimmed().isEmpty() && message.trimmed().isEmpty())) {
    return nullptr;
  }
  Q_ASSERT(QThread::currentThread() == host->thread());

  const auto existing = host->findChildren<InAppToast *>(QStringLiteral("commonUiInAppToast"),
                                                         Qt::FindDirectChildrenOnly);
  for (InAppToast *toast : existing) {
    if (!toast->m_dismissing && !toast->m_stackable) {
      toast->setContent(title, message, ToastSeverity::Neutral);
      toast->present(durationMs);
      return toast;
    }
  }

  auto *toast = new InAppToast(host);
  toast->setContent(title, message, ToastSeverity::Neutral);
  toast->present(durationMs);
  return toast;
}

InAppToast *InAppToast::postStacked(QWidget *host, const QString &title,
                                    const QString &message, ToastSeverity severity,
                                    int durationMs) {
  if (!host || (title.trimmed().isEmpty() && message.trimmed().isEmpty())) {
    return nullptr;
  }
  Q_ASSERT(QThread::currentThread() == host->thread());

  auto *toast = new InAppToast(host);
  toast->m_stackable = true;
  toast->setContent(title, message, severity);
  toast->present(durationMs);
  return toast;
}

InAppToast::InAppToast(QWidget *host) : QFrame(host), m_host(host) {
  setObjectName(QStringLiteral("commonUiInAppToast"));
  setFrameShape(QFrame::NoFrame);
  setAttribute(Qt::WA_StyledBackground);
  setAttribute(Qt::WA_ShowWithoutActivating);
  setFocusPolicy(Qt::NoFocus);

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(scalePx(DesignTokens::Popover::PaddingX),
                             scalePx(DesignTokens::Popover::PaddingY),
                             scalePx(DesignTokens::Popover::PaddingX),
                             scalePx(DesignTokens::Popover::PaddingY));
  layout->setSpacing(3);

  auto *titleRow = new QWidget(this);
  auto *titleLayout = new QHBoxLayout(titleRow);
  titleLayout->setContentsMargins(0, 0, 0, 0);
  titleLayout->setSpacing(scalePx(6));

  m_iconLabel = new QLabel(titleRow);
  m_iconLabel->setObjectName(QStringLiteral("commonUiInAppToastIcon"));
  m_iconLabel->setAlignment(Qt::AlignCenter);
  m_iconLabel->setFixedWidth(scalePx(16));
  m_iconLabel->setTextFormat(Qt::PlainText);
  m_iconLabel->setTextInteractionFlags(Qt::NoTextInteraction);
  setTextStyle(m_iconLabel, TextStyles::Title);
  titleLayout->addWidget(m_iconLabel, 0, Qt::AlignTop);

  // A toast's text is selectable like any other label: click-drag marks a word
  // or a line, and Ctrl+C copies it. The frame itself takes no focus, so the
  // window behind it does not lose its own focus when the toast appears.
  m_titleLabel = new QLabel(titleRow);
  m_titleLabel->setObjectName(QStringLiteral("commonUiInAppToastTitle"));
  m_titleLabel->setTextFormat(Qt::PlainText);
  m_titleLabel->setWordWrap(true);
  m_titleLabel->setTextInteractionFlags(Qt::TextSelectableByMouse |
                                        Qt::TextSelectableByKeyboard);
  setTextStyle(m_titleLabel, TextStyles::Title);
  titleLayout->addWidget(m_titleLabel, 1);
  layout->addWidget(titleRow);

  m_messageLabel = new QLabel(this);
  m_messageLabel->setObjectName(QStringLiteral("commonUiInAppToastMessage"));
  m_messageLabel->setTextFormat(Qt::PlainText);
  m_messageLabel->setWordWrap(true);
  m_messageLabel->setTextInteractionFlags(Qt::TextSelectableByMouse |
                                          Qt::TextSelectableByKeyboard);
  setTextStyle(m_messageLabel, TextStyles::Muted);
  layout->addWidget(m_messageLabel);

  m_timer.setSingleShot(true);
  connect(&m_timer, &QTimer::timeout, this, &InAppToast::dismiss);
  if (host) {
    host->installEventFilter(this);
  }
}

void InAppToast::setContent(const QString &title, const QString &message,
                            ToastSeverity severity) {
  m_title = title;
  m_message = message;
  m_severity = severity;
  m_iconLabel->setText(severityGlyph(severity));
  m_iconLabel->setVisible(!m_iconLabel->text().isEmpty());
  m_titleLabel->setText(title);
  m_titleLabel->setVisible(!title.isEmpty());
  m_messageLabel->setText(message);
  m_messageLabel->setVisible(!message.isEmpty());
  setAccessibleName(title.isEmpty() ? message : title + QStringLiteral(". ") + message);
}

void InAppToast::present(int durationMs) {
  m_dismissing = false;
  const int effectiveDuration = durationMs <= 0 ? kDefaultDurationMs
                                                  : qMin(durationMs, kMaximumDurationMs);
  m_timer.start(effectiveDuration);
  m_order = ++g_nextToastOrder;
  QWidget::show();
  raise();
  repositionForHost(m_host);
}

void InAppToast::fitToHost() {
  if (!m_host) {
    return;
  }

  const QSize hostSize = m_host->size();
  const int availableWidth = qMax(1, hostSize.width() - 2 * kToastMargin);
  const int availableHeight = qMax(1, hostSize.height() - 2 * kToastMargin);
  const int maximumWidth = qMin(kMaximumToastWidth, availableWidth);
  setMinimumWidth(qMin(kMinimumToastWidth, maximumWidth));
  setMaximumWidth(maximumWidth);
  setMinimumHeight(0);
  setMaximumHeight(availableHeight);
  adjustSize();
}

void InAppToast::repositionForHost(QWidget *host) {
  if (!host) {
    return;
  }

  QList<InAppToast *> toasts = host->findChildren<InAppToast *>(
      QStringLiteral("commonUiInAppToast"), Qt::FindDirectChildrenOnly);
  toasts.erase(std::remove_if(toasts.begin(), toasts.end(), [](const InAppToast *toast) {
                 return toast->m_dismissing || toast->isHidden();
               }),
               toasts.end());
  std::sort(toasts.begin(), toasts.end(), [](const InAppToast *left, const InAppToast *right) {
    return left->m_order < right->m_order;
  });

  for (InAppToast *toast : toasts) {
    toast->fitToHost();
  }

  // REGRESSION GUARD: Reserve host-declared bottom chrome (e.g. a footer bar)
  // so floating toasts never overlap bottom-right interactive controls.
  const int bottomInset = host->property("commonUiBottomOverlayInset").toInt();
  int bottom = host->height() - kToastMargin - bottomInset;
  for (auto it = toasts.crbegin(); it != toasts.crend(); ++it) {
    InAppToast *toast = *it;
    const int x = qMax(0, host->width() - toast->width() - kToastMargin);
    const int y = bottom - toast->height();
    toast->move(x, y);
    bottom = y - kToastStackSpacing;
  }
}

void InAppToast::dismiss() {
  if (m_dismissing) {
    return;
  }
  m_dismissing = true;
  m_timer.stop();
  hide();
  repositionForHost(m_host);
  emit dismissed(this);
  deleteLater();
}

void InAppToast::paintEvent(QPaintEvent *) {
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing);
  const QRectF card = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
  const qreal radius = scalePx(ThemeCore::ContractToastRadiusPx);
  const QColor accent = accentColor(m_severity);
  QPainterPath path;
  path.addRoundedRect(card, radius, radius);
  painter.setClipPath(path);
  painter.fillPath(path, themeColor(ColorRole::Surface));
  painter.fillRect(QRectF(card.left(), card.top(),
                          scalePx(ThemeCore::ContractToastAccentWidthPx), card.height()),
                   accent);
  painter.setClipping(false);
  StylePrivate::drawInsetShadow(&painter, card, radius);
}

bool InAppToast::eventFilter(QObject *watched, QEvent *event) {
  if (watched == m_host) {
    switch (event->type()) {
    case QEvent::Resize:
    case QEvent::Show:
      repositionForHost(m_host);
      break;
    case QEvent::Hide:
    case QEvent::Close:
      dismiss();
      break;
    default:
      break;
    }
  }
  return QFrame::eventFilter(watched, event);
}

} // namespace CommonUi
