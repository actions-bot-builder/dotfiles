#include "tabs/dialogs_toasts_tab.h"
#include <common-qt/ui.h>

#include <common-qt/preview_dialog.h>

#include <common-qt/widgets.h>

#include <QShowEvent>
#include <QTimer>

DialogsToastsTab::DialogsToastsTab(CommonUi::IssueLog *issueLog, QWidget *parent)
    : QWidget(parent), m_issueLog(issueLog) {
  setupUi();
}

void DialogsToastsTab::showEvent(QShowEvent *event) {
  QWidget::showEvent(event);
  if (m_hasShownToastStack) {
    return;
  }
  m_hasShownToastStack = true;
  QTimer::singleShot(0, this, &DialogsToastsTab::showToastStack);
}

void DialogsToastsTab::setupUi() {
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(12, 12, 12, 12);
  layout->setSpacing(10);

  auto *header = new QLabel(QStringLiteral("Dialogs and toasts"), this);
  CommonUi::setTextStyle(header, CommonUi::TextStyles::SectionWide);
  layout->addWidget(header);

  auto *btnGrid = new QGridLayout();
  btnGrid->setSpacing(8);

  auto *btnIssuesDialog = new QPushButton(QStringLiteral("Issues"), this);
  connect(btnIssuesDialog, &QPushButton::clicked, this, &DialogsToastsTab::openIssuesDialog);
  btnGrid->addWidget(btnIssuesDialog, 0, 0);

  auto *btnErrDetails = new QPushButton(QStringLiteral("Error details"), this);
  connect(btnErrDetails, &QPushButton::clicked, this,
          &DialogsToastsTab::openSampleErrorDetailsDialog);
  btnGrid->addWidget(btnErrDetails, 0, 1);

  auto *btnPreview = new QPushButton(QStringLiteral("Preview"), this);
  connect(btnPreview, &QPushButton::clicked, this, &DialogsToastsTab::openSamplePreviewDialog);
  btnGrid->addWidget(btnPreview, 0, 2);

  auto *btnPopover = new QPushButton(QStringLiteral("Hover popover"), this);
  connect(btnPopover, &QPushButton::clicked, this, &DialogsToastsTab::showInteractiveHoverPopover);
  btnGrid->addWidget(btnPopover, 1, 0);

  auto *btnTagPopup = new QPushButton(QStringLiteral("Tag picker"), this);
  connect(btnTagPopup, &QPushButton::clicked, this, &DialogsToastsTab::openTagPopupBox);
  btnGrid->addWidget(btnTagPopup, 1, 1);

  auto *btnSelectPopup = new QPushButton(QStringLiteral("Selection picker"), this);
  connect(btnSelectPopup, &QPushButton::clicked, this, &DialogsToastsTab::openSelectionPopupBox);
  btnGrid->addWidget(btnSelectPopup, 1, 2);

  auto *btnNotify = new QPushButton(QStringLiteral("Notification"), this);
  connect(btnNotify, &QPushButton::clicked, this, &DialogsToastsTab::triggerDesktopNotification);
  btnGrid->addWidget(btnNotify, 2, 0);

  auto *btnThemedDialog = new QPushButton(QStringLiteral("Themes"), this);
  connect(btnThemedDialog, &QPushButton::clicked, this, &DialogsToastsTab::openThemedDialog);
  btnGrid->addWidget(btnThemedDialog, 2, 1);

  layout->addLayout(btnGrid);

  auto *contextMenuArea = new QFrame(this);
  contextMenuArea->setFrameShape(QFrame::NoFrame);
  CommonUi::setStyleVariant(contextMenuArea, CommonUi::StyleVariant::Panel);
  contextMenuArea->setMinimumHeight(CommonUi::scalePx(48));
  contextMenuArea->setContextMenuPolicy(Qt::CustomContextMenu);
  auto *cmLayout = new QVBoxLayout(contextMenuArea);
  const int contextInset = CommonUi::scalePx(8);
  cmLayout->setContentsMargins(contextInset, contextInset, contextInset, contextInset);
  auto *cmLabel = new QLabel(QStringLiteral("Right-click for file actions"), contextMenuArea);
  CommonUi::setTextStyle(cmLabel, CommonUi::TextStyles::Caption);
  cmLayout->addWidget(cmLabel);
  connect(contextMenuArea, &QFrame::customContextMenuRequested, this,
          &DialogsToastsTab::showSampleContextMenu);
  layout->addWidget(contextMenuArea);

  auto *footerHeading = new QLabel(QStringLiteral("Footer"), this);
  CommonUi::setTextStyle(footerHeading, CommonUi::TextStyles::Section);
  layout->addWidget(footerHeading);

  const auto controlHeight = [](const CommonUi::FooterPanel *panel) {
    const QMargins margins = panel->layout()->contentsMargins();
    return panel->minimumHeight() - margins.top() - margins.bottom();
  };
  const auto makeIssueButton = [&controlHeight](CommonUi::FooterPanel *panel,
                                                 CommonUi::IssueSeverity severity) {
    auto *button = new QToolButton(panel);
    button->setAutoRaise(false);
    button->setFixedSize(controlHeight(panel), controlHeight(panel));
    CommonUi::setCompact(button);
    CommonUi::setStyleVariant(button, CommonUi::StyleVariant::PanelButton);
    button->setIcon(CommonUi::issueSeverityIcon(severity));
    button->setIconSize(QSize(14, 14));
    button->setToolTip(QStringLiteral("Issues"));
    return button;
  };
  const auto makePanelButton = [](const QString &text, QWidget *parent) {
    auto *button = new CommonUi::SmallButton(text, parent);
    CommonUi::setStyleVariant(button, CommonUi::StyleVariant::PanelButton);
    CommonUi::setTextStyle(
        button, {CommonUi::ColorRole::DimText, CommonUi::FontScale::Xxs, false});
    return button;
  };

  auto *untrackedPanel = new CommonUi::FooterPanel(this);
  auto *untrackedButton = new CommonUi::SmallButton(
      QStringLiteral("2 media items untracked"), untrackedPanel);
  untrackedButton->setFixedHeight(controlHeight(untrackedPanel));
  untrackedButton->setCursor(Qt::PointingHandCursor);
  connect(untrackedButton, &QPushButton::clicked, this, &DialogsToastsTab::openIssuesDialog);
  CommonUi::setStyleVariant(untrackedButton, CommonUi::StyleVariant::PanelButton);
  CommonUi::setTextStyle(
      untrackedButton, {CommonUi::ColorRole::DimText, CommonUi::FontScale::Xxs, false});
  untrackedPanel->rightLayout()->addWidget(untrackedButton);
  untrackedPanel->addRightDivider();
  untrackedPanel->rightLayout()->addWidget(
      makeIssueButton(untrackedPanel, CommonUi::IssueSeverity::Warning));
  layout->addWidget(untrackedPanel);

  const auto addFooterMessage = [this, layout, &makeIssueButton](
                                    const QString &message, CommonUi::ColorRole textRole,
                                    CommonUi::IssueSeverity severity) {
    auto *panel = new CommonUi::FooterPanel(this);
    auto *messageLabel = new QLabel(message, panel);
    CommonUi::setTextStyle(messageLabel, {textRole, CommonUi::FontScale::Xs, false});
    panel->leftLayout()->addWidget(messageLabel);

    auto *review = new CommonUi::SmallButton(QStringLiteral("Review"), panel);
    review->setFixedHeight(panel->minimumHeight() - 2 * CommonUi::scalePx(1));
    review->setCursor(Qt::PointingHandCursor);
    CommonUi::setStyleVariant(review, CommonUi::StyleVariant::PanelButton);
    CommonUi::setTextStyle(
        review, {CommonUi::ColorRole::DimText, CommonUi::FontScale::Xxs, false});
    connect(review, &QPushButton::clicked, this, &DialogsToastsTab::openIssuesDialog);
    panel->rightLayout()->addWidget(review);
    panel->addRightDivider();
    panel->rightLayout()->addWidget(makeIssueButton(panel, severity));
    layout->addWidget(panel);
  };
  addFooterMessage(QStringLiteral("Connection refused"), CommonUi::ColorRole::WarningText,
                   CommonUi::IssueSeverity::Warning);
  addFooterMessage(QStringLiteral("Metadata refresh failed"), CommonUi::ColorRole::ErrorText,
                   CommonUi::IssueSeverity::Error);

  auto *dividedFooter = new CommonUi::FooterPanel(this);
  auto *statusText = new QLabel(QStringLiteral("Media"), dividedFooter);
  CommonUi::setTextStyle(statusText, CommonUi::TextStyles::Muted);
  dividedFooter->leftLayout()->addWidget(statusText);
  dividedFooter->addLeftDivider();
  auto *libraryText = new QLabel(QStringLiteral("Library"), dividedFooter);
  CommonUi::setTextStyle(libraryText, CommonUi::TextStyles::Muted);
  dividedFooter->leftLayout()->addWidget(libraryText);
  auto *issuesButton = makePanelButton(QStringLiteral("Issues"), dividedFooter);
  connect(issuesButton, &QPushButton::clicked, this, &DialogsToastsTab::openIssuesDialog);
  dividedFooter->rightLayout()->addWidget(issuesButton);
  dividedFooter->addRightDivider();
  auto *themesButton = makePanelButton(QStringLiteral("Themes"), dividedFooter);
  connect(themesButton, &QPushButton::clicked, this,
          &DialogsToastsTab::openThemedDialog);
  dividedFooter->rightLayout()->addWidget(themesButton);
  layout->addWidget(dividedFooter);

  auto *toastHeading = new QLabel(QStringLiteral("In-app toasts"), this);
  CommonUi::setTextStyle(toastHeading, CommonUi::TextStyles::Section);
  layout->addWidget(toastHeading);

  auto *toastButtons = new QHBoxLayout();
  auto *warningToastButton = new QPushButton(QStringLiteral("Warning"), this);
  connect(warningToastButton, &QPushButton::clicked, this, &DialogsToastsTab::showWarningToast);
  toastButtons->addWidget(warningToastButton);
  auto *errorToastButton = new QPushButton(QStringLiteral("Error"), this);
  connect(errorToastButton, &QPushButton::clicked, this, &DialogsToastsTab::showErrorToast);
  toastButtons->addWidget(errorToastButton);
  auto *stackToastButton = new QPushButton(QStringLiteral("Stack three"), this);
  connect(stackToastButton, &QPushButton::clicked, this, &DialogsToastsTab::showToastStack);
  toastButtons->addWidget(stackToastButton);
  toastButtons->addStretch(1);
  layout->addLayout(toastButtons);
  layout->addStretch(1);
}

void DialogsToastsTab::showWarningToast() {
  const QString title = QStringLiteral("[Warning] Network error addIgnored");
  m_issueLog->add(QStringLiteral("network:addIgnored"), CommonUi::IssueSeverity::Warning,
                  title, QStringLiteral("Connection refused"));
  CommonUi::InAppToast::postStacked(this, title, QStringLiteral("Connection refused"),
                                   CommonUi::ToastSeverity::Warning, 8000);
}

void DialogsToastsTab::showErrorToast() {
  const QString title = QStringLiteral("[Error] Network error refreshItemMetadata");
  m_issueLog->add(QStringLiteral("network:refreshItemMetadata"), CommonUi::IssueSeverity::Error,
                  title, QStringLiteral("Metadata refresh failed"));
  CommonUi::InAppToast::postStacked(
      this, title, QStringLiteral("Metadata refresh failed"), CommonUi::ToastSeverity::Error,
      8000);
}

void DialogsToastsTab::showToastStack() {
  CommonUi::InAppToast::postStacked(this, QStringLiteral("Changes saved"),
                                   QStringLiteral("Your changes were saved."),
                                   CommonUi::ToastSeverity::Success, 9000);
  showWarningToast();
  showErrorToast();
}

void DialogsToastsTab::openIssuesDialog() {
  auto *dialog = new CommonUi::IssuesDialog(m_issueLog, this);
  dialog->exec();
}

void DialogsToastsTab::openSampleErrorDetailsDialog() {
  CommonUi::ApiErrorInfo err;
  err.httpStatus = 422;
  err.endpoint = QStringLiteral("/api/items");
  err.method = QStringLiteral("POST");
  err.errorCode = QStringLiteral("VALIDATION_ERROR");
  err.message = QStringLiteral("Field 'title' must be non-empty UTF-8 string");
  err.rawResponse = QByteArrayLiteral("{\"error\":\"Unprocessable Entity\",\"field\":\"title\"}");

  auto *dialog = new CommonUi::ErrorDetailsDialog(err, this);
  dialog->exec();
}

void DialogsToastsTab::openSamplePreviewDialog() {
  QPixmap pm(640, 480);
  pm.fill(CommonUi::themeColor(CommonUi::ColorRole::FocusedSurface));
  QPainter painter(&pm);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setPen(CommonUi::themeColor(CommonUi::ColorRole::Accent));
  QFont f = painter.font();
  f.setPointSize(16);
  f.setBold(true);
  painter.setFont(f);
  painter.drawText(pm.rect(), Qt::AlignCenter, QStringLiteral("Preview"));
  painter.setPen(CommonUi::themeColor(CommonUi::ColorRole::PrimaryText));
  f.setPointSize(11);
  f.setBold(false);
  painter.setFont(f);
  painter.drawText(pm.rect().adjusted(0, 60, 0, 0), Qt::AlignCenter,
                   QStringLiteral("Click or press Esc to close"));
  painter.end();

  CommonUi::PreviewDialog::showPreview(pm, QString(), this);
}

void DialogsToastsTab::showInteractiveHoverPopover() {
  if (!m_hoverPopover) {
    m_hoverPopover = new CommonUi::HoverPopover(this);
    auto *content = new QLabel(QStringLiteral("<b>Details</b><br/>More information appears here."));
    content->setMargin(CommonUi::scalePx(10));
    m_hoverPopover->setContentWidget(content);
    m_hoverPopover->setAttribute(Qt::WA_TransparentForMouseEvents);
  }
  if (m_hoverPopover->isVisible()) {
    m_hoverPopover->hide();
  } else {
    m_hoverPopover->showAt(QCursor::pos());
    m_hoverPopover->hideAfter(2000);
  }
}

void DialogsToastsTab::openTagPopupBox() {
  auto *popup = new CommonUi::TagPopupBox(
      {QStringLiteral("Favorites"), QStringLiteral("Watch later"),
       QStringLiteral("Animation"), QStringLiteral("Drama"),
       QStringLiteral("Classic"), QStringLiteral("Family")},
      {QStringLiteral("Favorites"), QStringLiteral("Watch later")}, this);
  connect(popup, &CommonUi::TagPopupBox::tagsChanged, this, [this](const QStringList &tags) {
    emit statusMessage(QStringLiteral("Tags selected: %1").arg(tags.join(QStringLiteral(", "))));
  });
  popup->move(QCursor::pos());
  popup->show();
}

void DialogsToastsTab::openSelectionPopupBox() {
  auto *popup = new CommonUi::SelectionPopupBox(
      {QStringLiteral("Small"), QStringLiteral("Medium"), QStringLiteral("Large")},
      {QStringLiteral("Medium")}, this, true, QStringLiteral("Choose a size:"));
  connect(popup, &CommonUi::SelectionPopupBox::selectionChanged, this,
          [this](const QStringList &items) {
            emit statusMessage(QStringLiteral("Picked: %1").arg(items.join(QStringLiteral(", "))));
          });
  popup->move(QCursor::pos());
  popup->show();
}

void DialogsToastsTab::openThemedDialog() {
  QDialog dialog(this);
  QVBoxLayout *layout = CommonUi::initDialog(&dialog, QStringLiteral("Themes"), 360, 180);
  auto *text = new QLabel(
      QStringLiteral("Use Theme Editor to adjust colors, text size, and spacing."), &dialog);
  text->setWordWrap(true);
  layout->addWidget(text);
  layout->addStretch(1);
  CommonUi::addDialogButtons(layout, &dialog, QStringLiteral("Close"));
  dialog.exec();
}

void DialogsToastsTab::triggerDesktopNotification() {
  CommonUi::Notification::sendNotification(
      QStringLiteral("Style Debugger"), QStringLiteral("You have a new notification."));
  emit statusMessage(QStringLiteral("Notification sent"));
}

void DialogsToastsTab::showSampleContextMenu(const QPoint &pos) {
  auto *senderWidget = qobject_cast<QWidget *>(sender());
  if (!senderWidget)
    return;
  QMenu menu(this);
  CommonUi::ContextMenu::populateStandardFileActions(
      &menu, QDir::homePath() + QStringLiteral("/file.txt"),
      QStringLiteral("https://doc.qt.io/qt-6/qdesktopservices.html"));
  menu.exec(senderWidget->mapToGlobal(pos));
}
