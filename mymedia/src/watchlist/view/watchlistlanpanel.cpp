#include "watchlist/view/watchlistlanpanel.h"

#include "api/watchlistclient.h"
#include "watchlist/model/watchlistmodel.h"

#include <common-qt/inset_panel.h>
#include <common-qt/small_button.h>
#include <common-qt/text_popover.h>
#include <common-qt/ui.h>

#include <QCursor>
#include <QEvent>
#include <QFrame>
#include <QLabel>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QSignalBlocker>
#include <QTimer>

#include <algorithm>

namespace {
QPixmap lanPeerDot(CommonUi::ColorRole role) {
  const int diameter = CommonUi::scalePx(8);
  QPixmap pixmap(diameter, diameter);
  pixmap.fill(Qt::transparent);

  QPainter painter(&pixmap);
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setPen(Qt::NoPen);
  painter.setBrush(CommonUi::themeColor(role));
  painter.drawEllipse(QRectF(0.5, 0.5, diameter - 1.0, diameter - 1.0));
  return pixmap;
}
} // namespace

WatchlistLANPanel::WatchlistLANPanel(WatchlistClient *client, WatchlistModel *model,
                                     QWidget *parent)
    : QObject(parent), m_client(client), m_model(model) {
  m_panel = new CommonUi::InsetPanel(parent);
  m_panel->setObjectName(QStringLiteral("watchlistLanPanel"));
  auto *lanLayout = m_panel->contentLayout();

  m_dotLabel = new QLabel(m_panel);
  m_dotLabel->setObjectName(QStringLiteral("watchlistLanDot"));
  m_dotLabel->setAlignment(Qt::AlignCenter);
  m_dotLabel->setFixedSize(CommonUi::scalePx(10), CommonUi::scalePx(10));
  // REGRESSION GUARD: Use DimText (not ErrorText) when no LAN peers are found
  // so solo users never see a false red error dot; hide the panel while empty.
  m_dotLabel->setPixmap(lanPeerDot(CommonUi::ColorRole::DimText));
  lanLayout->addWidget(m_dotLabel, 0, Qt::AlignVCenter);

  m_countLabel = new QLabel(QStringLiteral("No peers"), m_panel);
  m_countLabel->setObjectName(QStringLiteral("watchlistLanCount"));
  m_countLabel->setAlignment(Qt::AlignVCenter);
  CommonUi::setTextStyle(m_countLabel,
                         {CommonUi::ColorRole::DimText, CommonUi::FontScale::Xxs, true});
  lanLayout->addWidget(m_countLabel, 0, Qt::AlignVCenter);

  m_connectDivider = m_panel->addDivider();
  m_connectDivider->setObjectName(QStringLiteral("watchlistLanConnectDivider"));
  m_connectDivider->hide();

  m_connectButton = new CommonUi::SmallButton(QStringLiteral("Connect"), m_panel);
  m_connectButton->setObjectName(QStringLiteral("watchlistLanConnect"));
  m_connectButton->setCheckable(true);
  m_connectButton->setFixedHeight(
      m_panel->minimumHeight() - lanLayout->contentsMargins().top()
          - lanLayout->contentsMargins().bottom());
  CommonUi::setTextStyle(
      m_connectButton, {CommonUi::ColorRole::SecondaryText, CommonUi::FontScale::Xxs, true});
  m_connectButton->setToolTip(
      QStringLiteral("Ask discovered peers to serve their available media read-only"));
  CommonUi::setStyleVariant(m_connectButton, CommonUi::StyleVariant::PanelButton);
  m_connectButton->hide();
  lanLayout->addWidget(m_connectButton, 0, Qt::AlignVCenter);

  m_popover = new CommonUi::TextPopover(parent);
  m_popover->setObjectName(QStringLiteral("watchlistLanPopover"));
  m_popover->setAttribute(Qt::WA_TransparentForMouseEvents);
  m_popover->setWindowFlag(Qt::WindowTransparentForInput);
  m_panel->installEventFilter(this);
  m_dotLabel->installEventFilter(this);
  m_countLabel->installEventFilter(this);
  m_connectDivider->installEventFilter(this);
  m_connectButton->installEventFilter(this);

  connect(m_connectButton, &QPushButton::toggled, this, [this](bool checked) {
    CommonUi::setStyleVariant(m_connectButton,
                              checked ? CommonUi::StyleVariant::Accent
                                      : CommonUi::StyleVariant::PanelButton);
    if (!m_client) {
      return;
    }
    m_connecting = true;
    m_connectFailed = false;
    m_connectButton->setEnabled(false);
    m_model->setLanPeerState(m_peers, false);
    QPointer<WatchlistLANPanel> self(this);
    m_client->setLANServing(checked, [self, checked](bool succeeded) {
      if (!self) {
        return;
      }
      self->m_connecting = false;
      self->m_connectFailed = checked && !succeeded;
      self->m_model->setLanPeerState(self->m_peers, self->m_connectFailed);
      if (!succeeded && self->m_connectButton) {
        const QSignalBlocker blocker(self->m_connectButton);
        self->m_connectButton->setChecked(!checked);
        CommonUi::setStyleVariant(self->m_connectButton,
                                  !checked ? CommonUi::StyleVariant::Accent
                                           : CommonUi::StyleVariant::PanelButton);
      }
      if (self->m_connectButton) {
        self->m_connectButton->setEnabled(true);
      }
      emit self->refreshPeersRequested();
    });
  });
}

bool WatchlistLANPanel::serveOnLAN() const {
  return m_connectButton && m_connectButton->isChecked();
}

void WatchlistLANPanel::updatePeers(const QList<WatchlistLANPeer> &peers) {
  m_peers = peers;

  if (m_connectButton && !m_connecting) {
    const bool anyServing = std::any_of(peers.cbegin(), peers.cend(),
                                        [](const WatchlistLANPeer &peer) {
                                          return peer.serving;
                                        });
    const QSignalBlocker blocker(m_connectButton);
    m_connectButton->setChecked(anyServing);
    CommonUi::setStyleVariant(m_connectButton,
                              anyServing ? CommonUi::StyleVariant::Accent
                                         : CommonUi::StyleVariant::PanelButton);
  }
  if (m_connectDivider && m_connectButton) {
    m_connectDivider->setVisible(!peers.isEmpty());
    m_connectButton->setVisible(!peers.isEmpty());
  }
  const bool hasPeers = !peers.isEmpty();
  if (m_panel) {
    m_panel->setVisible(hasPeers);
  }
  if (m_dotLabel && m_countLabel) {
    m_dotLabel->setPixmap(lanPeerDot(hasPeers ? CommonUi::ColorRole::SuccessText
                                              : CommonUi::ColorRole::DimText));
    m_countLabel->setText(hasPeers ? (peers.size() == 1 ? QStringLiteral("1 peer")
                                                       : QStringLiteral("%1 peers").arg(peers.size()))
                                   : QStringLiteral("No peers"));
    CommonUi::setTextStyle(m_countLabel,
                           {hasPeers ? CommonUi::ColorRole::SecondaryText
                                     : CommonUi::ColorRole::DimText,
                            CommonUi::FontScale::Xxs, true});
  }
  m_model->setLanPeerState(peers, m_connectFailed);
}

bool WatchlistLANPanel::eventFilter(QObject *obj, QEvent *event) {
  if (obj == m_panel || obj == m_dotLabel || obj == m_countLabel ||
      obj == m_connectDivider || obj == m_connectButton) {
    const QEvent::Type type = event->type();
    if (type == QEvent::Enter && m_panel) {
      if (!m_popover || !m_popover->isVisible()) {
        showPeersPopover();
      }
    } else if (type == QEvent::Hide && obj == m_panel && m_popover) {
      m_popover->hide();
    } else if (type == QEvent::Leave && m_panel && m_popover) {
      // Do not gate hide on QCursor::pos(): on Wayland it stays stale at the
      // last coordinate inside the panel after leaving the surface.
      if (obj == m_panel) {
        m_popover->hide();
      } else {
        const QPointer<CommonUi::InsetPanel> panel(m_panel);
        const QPointer<CommonUi::TextPopover> popover(m_popover);
        QTimer::singleShot(0, this, [panel, popover]() {
          if (!panel || !popover) {
            return;
          }
          if (!panel->underMouse()) {
            popover->hide();
          }
        });
      }
    }
  }
  return QObject::eventFilter(obj, event);
}

void WatchlistLANPanel::showPeersPopover() {
  if (!m_popover) {
    return;
  }
  QStringList lines;
  if (m_peers.isEmpty()) {
    lines.append(QStringLiteral("No peers discovered on the local network."));
  } else {
    lines.append(QStringLiteral("Discovered LAN peers:"));
    for (const auto &peer : m_peers) {
      if (peer.serving && peer.port > 0) {
        lines.append(QStringLiteral("• %1 (serving on port %2)").arg(peer.hostname).arg(peer.port));
      } else if (peer.serving) {
        lines.append(QStringLiteral("• %1 (serving)").arg(peer.hostname));
      } else {
        lines.append(QStringLiteral("• %1 (not serving)").arg(peer.hostname));
      }
    }
  }
  m_popover->showText(lines.join(QLatin1Char('\n')), QCursor::pos());
}
