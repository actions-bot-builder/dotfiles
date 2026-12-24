#include "media/tree/mediatreepopup.h"
#include <common-qt/ui.h>
#include "media/tree/mediatreewidget.h"


#include <common-qt/widgets.h>

MediaTreePopup::MediaTreePopup(CommonUi::ThumbnailManager *thumbMgr, QWidget *parentWindow)
    : CommonUi::OverlayPanel(parentWindow) {
  setObjectName("mediaTreePopup");

  m_pathLabel = new QLabel(panel());
  m_pathLabel->setObjectName("mediaTreePopupPath");
  CommonUi::setTextStyle(m_pathLabel,
                         {CommonUi::ColorRole::SecondaryText, CommonUi::FontScale::Xs, false});
  m_pathLabel->setWordWrap(true);
  panelLayout()->addWidget(m_pathLabel);

  m_tree = new MediaTreeWidget(thumbMgr, panel());
  // The overlay body already draws the panel's rounded frame; a border on the
  // tree inside it would be a second rectangle with four more corners.
  CommonUi::makeFlat(m_tree->treeView());
  connect(m_tree, &MediaTreeWidget::mediaActivated, this, [this](const QString &path) {
    emit fileActivated(path);
    CommonUi::ShellActions::openFile(path);
    hide();
  });
  panelLayout()->addWidget(m_tree, 1);

  auto *hint = new QLabel(QStringLiteral("Click: toggle folder &nbsp;•&nbsp; Double-click / Enter: "
                                         "play &nbsp;•&nbsp; Del: delete file &nbsp;•&nbsp; "
                                         "Right-click: reveal, copy path, delete &nbsp;•&nbsp; "
                                         "Esc: close"),
                          panel());
  hint->setTextFormat(Qt::RichText);
  CommonUi::setStyleVariant(hint, CommonUi::StyleVariant::Hint);
  panelLayout()->addWidget(hint);

  // Keep keyboard focus inside while the popup is up, so Tab cannot reach the
  // dimmed widgets behind it.
  m_treeView = m_tree->treeView();
  m_treeView->installEventFilter(this);
}

void MediaTreePopup::setChildDisplayNames(const QHash<QString, QString> &namesByPath) {
  m_tree->setChildDisplayNames(namesByPath);
}

QStringList MediaTreePopup::topLevelChildPaths() const {
  return m_tree->topLevelChildPaths();
}

void MediaTreePopup::showAtPath(const QList<QString> &rootFolders, const QString &targetPath,
                                const QString &lastPlayedPath) {
  m_tree->setRootFolders(rootFolders);
  m_tree->setLastPlayedPath(lastPlayedPath);

  const QFileInfo info(targetPath);
  const QString name = info.fileName();
  setHeaderText(name.isEmpty() ? QStringLiteral("Media folders") : name);
  m_pathLabel->setText(QDir::toNativeSeparators(targetPath));
  m_pathLabel->setToolTip(targetPath);

  showOver();

  if (!m_tree->focusPath(targetPath)) {
    m_pathLabel->setText(QStringLiteral("%1\n(path not available)")
                             .arg(QDir::toNativeSeparators(targetPath)));
    m_tree->treeView()->setFocus();
  }
}

bool MediaTreePopup::eventFilter(QObject *watched, QEvent *event) {
  if (m_treeView && watched == m_treeView && event->type() == QEvent::KeyPress) {
    const int key = static_cast<QKeyEvent *>(event)->key();
    if (key == Qt::Key_Tab || key == Qt::Key_Backtab) {
      return true;
    }
  }
  return CommonUi::OverlayPanel::eventFilter(watched, event);
}
