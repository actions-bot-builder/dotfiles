#pragma once

#include "core/models.h"

#include <QList>
#include <QObject>

class QEvent;
class QFrame;
class QLabel;
class QWidget;
class WatchlistClient;
class WatchlistModel;

namespace CommonUi {
class InsetPanel;
class SmallButton;
class TextPopover;
}

/// LAN peer indicator and read-only "Connect" toggle for the filter bar.
class WatchlistLANPanel : public QObject {
  Q_OBJECT
public:
  WatchlistLANPanel(WatchlistClient *client, WatchlistModel *model, QWidget *parent);

  CommonUi::InsetPanel *panel() const { return m_panel; }
  CommonUi::SmallButton *connectButton() const { return m_connectButton; }
  bool serveOnLAN() const;
  void updatePeers(const QList<WatchlistLANPeer> &peers);

signals:
  void refreshPeersRequested();

protected:
  bool eventFilter(QObject *obj, QEvent *event) override;

private:
  void showPeersPopover();

  WatchlistClient *m_client = nullptr;
  WatchlistModel *m_model = nullptr;
  CommonUi::InsetPanel *m_panel = nullptr;
  QLabel *m_dotLabel = nullptr;
  QLabel *m_countLabel = nullptr;
  QFrame *m_connectDivider = nullptr;
  CommonUi::SmallButton *m_connectButton = nullptr;
  CommonUi::TextPopover *m_popover = nullptr;
  QList<WatchlistLANPeer> m_peers;
  bool m_connecting = false;
  bool m_connectFailed = false;
};
