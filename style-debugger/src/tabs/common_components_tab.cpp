#include "tabs/common_components_tab.h"
#include <common-qt/ui.h>

#include <common-qt/auto_save_buffer.h>

#include <common-qt/widgets.h>
#include <QSize>

CommonComponentsTab::CommonComponentsTab(QWidget *parent) : QWidget(parent) {
  setupUi();
}

void CommonComponentsTab::setupUi() {
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(8, 8, 8, 8);
  layout->setSpacing(8);

  auto *splitter = new CommonUi::GripSplitter(Qt::Horizontal, this);

  // Left pane: MasterDetailView
  auto *leftWidget = new QWidget(splitter);
  auto *leftLayout = new QVBoxLayout(leftWidget);
  leftLayout->setContentsMargins(0, 0, 4, 0);

  m_masterDetailView = new CommonUi::MasterDetailView(leftWidget);
  m_masterDetailView->setSearchPlaceholder(QStringLiteral("Search records…"));
  // A photograph of the tab cannot depend on a splitter that fills its panes
  // from a size hint: pin the master/detail ratio the snapshot shows.
  m_masterDetailView->setInitialSplitterSizes({260, 300});
  auto *mdModel = new QStandardItemModel(m_masterDetailView);
  for (int i = 1; i <= 24; ++i) {
    auto *item = new QStandardItem(QStringLiteral("Document Record #%1").arg(i));
    item->setData(
        QStringLiteral("Details for record #%1.\n\n"
                       "This record is ready for review.")
            .arg(i),
        Qt::UserRole);
    mdModel->appendRow(item);
  }
  m_masterDetailView->setModel(mdModel);

  auto *detailBox = new QWidget();
  auto *detailLayout = new QVBoxLayout(detailBox);
  auto *detailTitle = new QLabel(QStringLiteral("Select a record"), detailBox);
  CommonUi::setTextStyle(detailTitle,
                         {CommonUi::ColorRole::Accent, CommonUi::FontScale::Md, true});
  auto *detailBody = new QPlainTextEdit(detailBox);
  detailBody->setReadOnly(true);
  detailLayout->addWidget(detailTitle);
  detailLayout->addWidget(detailBody, 1);
  m_masterDetailView->setDetailWidget(detailBox);

  connect(m_masterDetailView, &CommonUi::MasterDetailView::currentChanged, this,
          [detailTitle, detailBody](const QModelIndex &cur, const QModelIndex &) {
            if (cur.isValid()) {
              detailTitle->setText(cur.data(Qt::DisplayRole).toString());
              detailBody->setPlainText(cur.data(Qt::UserRole).toString());
            }
          });

  leftLayout->addWidget(m_masterDetailView);
  splitter->addWidget(leftWidget);

  // Right pane: Scrollable CommonQt Components Showcase
  auto *rightScroll = new QScrollArea(splitter);
  rightScroll->setWidgetResizable(true);

  auto *rightContainer = new QWidget(rightScroll);
  auto *rightLayout = new QVBoxLayout(rightContainer);
  rightLayout->setContentsMargins(8, 8, 8, 8);
  rightLayout->setSpacing(12);

  // 1. Suggested tags
  auto *tagGroup1 = new QGroupBox(QStringLiteral("Suggested tags"), rightContainer);
  auto *tagLayout1 = new QVBoxLayout(tagGroup1);
  m_suggestionTagEditor = new CommonUi::TagChipEditor(tagGroup1);
  m_suggestionTagEditor->setSuggestions(
      {QStringLiteral("Favorites"), QStringLiteral("Watch later"), QStringLiteral("Animation"),
       QStringLiteral("Drama"), QStringLiteral("Classic"), QStringLiteral("Family")});
  m_suggestionTagEditor->setTags(
      {QStringLiteral("Favorites"), QStringLiteral("Watch later"), QStringLiteral("Animation")});
  connect(m_suggestionTagEditor, &CommonUi::TagChipEditor::tagsChanged, this,
          [this](const QStringList &tags) {
            Q_UNUSED(tags);
            emit statusMessage(QStringLiteral("Tags updated"));
          });
  tagLayout1->addWidget(m_suggestionTagEditor);
  rightLayout->addWidget(tagGroup1);

  // 2. Custom tags
  auto *tagGroup2 = new QGroupBox(QStringLiteral("Custom tags"), rightContainer);
  auto *tagLayout2 = new QVBoxLayout(tagGroup2);
  m_customTagEditor = new CommonUi::TagChipEditor(tagGroup2);
  m_customTagEditor->setAllowCustomTags(true);
  m_customTagEditor->setTags({QStringLiteral("Recently added"), QStringLiteral("Award winner")});
  connect(m_customTagEditor, &CommonUi::TagChipEditor::tagsChanged, this,
          [this](const QStringList &tags) {
            Q_UNUSED(tags);
            emit statusMessage(QStringLiteral("Tags updated"));
          });
  tagLayout2->addWidget(m_customTagEditor);
  rightLayout->addWidget(tagGroup2);

  // 3. Read-only tags
  auto *tagGroup3 = new QGroupBox(QStringLiteral("Read-only tags"), rightContainer);
  auto *tagLayout3 = new QVBoxLayout(tagGroup3);
  m_readOnlyTagEditor = new CommonUi::TagChipEditor(tagGroup3);
  m_readOnlyTagEditor->setTags(
      {QStringLiteral("Classics"), QStringLiteral("Award winners"), QStringLiteral("Staff picks")});
  m_readOnlyTagEditor->setEditable(false);
  tagLayout3->addWidget(m_readOnlyTagEditor);
  rightLayout->addWidget(tagGroup3);

  // 4. ResizableTextEdit
  auto *resGroup = new QGroupBox(QStringLiteral("Notes"), rightContainer);
  auto *resLayout = new QVBoxLayout(resGroup);
  m_resizableTextEdit = new CommonUi::ResizableTextEdit(
      QStringLiteral("Notes"),
      QStringLiteral("Drag the dotted grip handle below to expand or shrink"), resGroup);
  m_resizableTextEdit->setItems({QStringLiteral("~/Videos/Example Show"),
                                 QStringLiteral("~/Videos/Example Movie"),
                                 QStringLiteral("~/Downloads/Media")});
  resLayout->addWidget(m_resizableTextEdit);
  rightLayout->addWidget(resGroup);

  // 5. PathCompleter
  auto *pathGroup = new QGroupBox(QStringLiteral("Path"), rightContainer);
  auto *pathLayout = new QVBoxLayout(pathGroup);
  m_pathInput = new QLineEdit(pathGroup);
  m_pathInput->setPlaceholderText(
      QStringLiteral("Type path (e.g. ~/ or /tmp/) and press Tab to autocomplete…"));
  m_pathCompleter = new CommonUi::PathCompleter(this);
  m_pathCompleter->attachTo(m_pathInput);
  pathLayout->addWidget(m_pathInput);
  rightLayout->addWidget(pathGroup);

  // 6. Auto save
  auto *autoSaveGroup =
      new QGroupBox(QStringLiteral("Auto save"), rightContainer);
  auto *autoSaveLayout = new QVBoxLayout(autoSaveGroup);
  auto *autoSaveEdit = new QLineEdit(autoSaveGroup);
  autoSaveEdit->setPlaceholderText(QStringLiteral("Write a note"));
  auto *flushBtn = new CommonUi::SmallButton(QStringLiteral("Save now"), autoSaveGroup);
  m_autoSaveStatusLabel = new QLabel(QStringLiteral("Ready"), autoSaveGroup);
  CommonUi::setTextStyle(m_autoSaveStatusLabel, CommonUi::TextStyles::Caption);

  m_autoSaveBuffer = new CommonUi::AutoSaveBuffer<QString>(
      1500,
      [this](const QString &, const QString &) {
        m_autoSaveStatusLabel->setText(QStringLiteral("Saved"));
        emit statusMessage(QStringLiteral("Note saved"));
      },
      this);

  connect(autoSaveEdit, &QLineEdit::textChanged, this, [this](const QString &text) {
    m_autoSaveBuffer->stage(QStringLiteral("demo-key"), text);
    m_autoSaveStatusLabel->setText(QStringLiteral("Saving…"));
  });
  connect(flushBtn, &QPushButton::clicked, this, [this]() { m_autoSaveBuffer->flushNow(); });

  auto *asRow = new QHBoxLayout();
  asRow->addWidget(autoSaveEdit, 1);
  asRow->addWidget(flushBtn);
  autoSaveLayout->addLayout(asRow);
  autoSaveLayout->addWidget(m_autoSaveStatusLabel);
  rightLayout->addWidget(autoSaveGroup);

  // 7. StatusController
  auto *statusGrp = new QGroupBox(QStringLiteral("Status"), rightContainer);
  auto *statusLayout = new QVBoxLayout(statusGrp);
  auto *statusLbl = new QLabel(QStringLiteral("Ready"), statusGrp);
  auto *statusCtrl = new CommonUi::StatusController(statusLbl, CommonUi::TextStyles::Caption, statusGrp);
  statusCtrl->setDefaultText(QStringLiteral("Ready"));
  auto *hBtnLayout = new QHBoxLayout();

  auto *btnS = new QPushButton(QStringLiteral("Success"), statusGrp);
  connect(btnS, &QPushButton::clicked, this,
          [=]() { statusCtrl->showSuccess(QStringLiteral("Changes saved."), 2000); });
  auto *btnW = new QPushButton(QStringLiteral("Warning"), statusGrp);
  connect(btnW, &QPushButton::clicked, this,
          [=]() { statusCtrl->showWarning(QStringLiteral("Some artwork is missing."), 2000); });
  auto *btnE = new QPushButton(QStringLiteral("Error"), statusGrp);
  connect(btnE, &QPushButton::clicked, this,
          [=]() { statusCtrl->showError(QStringLiteral("Connection refused."), 2000); });
  auto *btnN = new QPushButton(QStringLiteral("Neutral"), statusGrp);
  connect(btnN, &QPushButton::clicked, this,
          [=]() { statusCtrl->showNeutral(QStringLiteral("No changes to save."), 2000); });

  hBtnLayout->addWidget(btnS);
  hBtnLayout->addWidget(btnW);
  hBtnLayout->addWidget(btnE);
  hBtnLayout->addWidget(btnN);

  statusLayout->addWidget(statusLbl);
  statusLayout->addLayout(hBtnLayout);
  rightLayout->addWidget(statusGrp);

  // 8. Search
  auto *slcGrp = new QGroupBox(QStringLiteral("Search"), rightContainer);
  auto *slcLayout = new QVBoxLayout(slcGrp);
  auto *slcSearch = new CommonUi::SearchLineEdit(
      QStringLiteral("Filter records"), slcGrp);
  auto *slcList = new QListWidget(slcGrp);
  slcList->addItems({QStringLiteral("The Last Garden"), QStringLiteral("Summer Roads"),
                     QStringLiteral("Quiet City"), QStringLiteral("Blue Horizon"),
                     QStringLiteral("The Long Weekend")});
  // Its own height, not the scroll area's leftover space: the photograph must
  // not depend on how much room the container happens to have.
  slcList->setFixedHeight(150);

  connect(slcSearch, &QLineEdit::textChanged, this, [slcList](const QString &text) {
    const QString query = text.toCaseFolded();
    for (int i = 0; i < slcList->count(); ++i) {
      QListWidgetItem *item = slcList->item(i);
      item->setHidden(!query.isEmpty() && !item->text().toCaseFolded().contains(query));
    }
  });

  auto *slcCtrl = new CommonUi::SearchListController(slcSearch, slcList, slcGrp);
  connect(
      slcCtrl, &CommonUi::SearchListController::activated, this, [this](const QModelIndex &idx) {
        emit statusMessage(QStringLiteral("Selected row %1").arg(idx.row()));
      });

  slcLayout->addWidget(slcSearch);
  slcLayout->addWidget(slcList);
  rightLayout->addWidget(slcGrp);

  // 9. Inset panels with actions and dividers.
  auto *panelGroup = new QGroupBox(QStringLiteral("Inset panels"), rightContainer);
  auto *panelGroupLayout = new QVBoxLayout(panelGroup);
  const auto makePanelButton = [](const QString &text, const QIcon &icon, QWidget *parent) {
    auto *button = new CommonUi::SmallButton(icon, text, parent);
    button->setIconSize(QSize(14, 14));
    CommonUi::setStyleVariant(button, CommonUi::StyleVariant::PanelButton);
    CommonUi::setTextStyle(
        button, {CommonUi::ColorRole::SecondaryText, CommonUi::FontScale::Xxs, true});
    return button;
  };

  auto *statusPanel = new CommonUi::InsetPanel(panelGroup);
  const int panelIconSize = CommonUi::scalePx(16);
  auto *statusIcon = new QLabel(statusPanel);
  statusIcon->setFixedSize(panelIconSize, panelIconSize);
  statusIcon->setPixmap(CommonUi::Icons::themeIcon(
                            {QStringLiteral("dialog-information"), QStringLiteral("info")},
                            QStyle::SP_MessageBoxInformation)
                            .pixmap(panelIconSize, panelIconSize));
  statusPanel->contentLayout()->addWidget(statusIcon, 0, Qt::AlignVCenter);
  auto *statusText = new QLabel(QStringLiteral("Media index is up to date"), statusPanel);
  CommonUi::setTextStyle(
      statusText, {CommonUi::ColorRole::SecondaryText, CommonUi::FontScale::Xs, true});
  statusPanel->contentLayout()->addWidget(statusText, 1, Qt::AlignVCenter);
  statusPanel->contentLayout()->addWidget(
      makePanelButton(QStringLiteral("Details"), CommonUi::Icons::fastIndex(), statusPanel));
  panelGroupLayout->addWidget(statusPanel);

  auto *locationPanel = new CommonUi::InsetPanel(panelGroup);
  auto *folderIcon = new QLabel(locationPanel);
  folderIcon->setFixedSize(panelIconSize, panelIconSize);
  folderIcon->setPixmap(CommonUi::Icons::openFolder().pixmap(panelIconSize, panelIconSize));
  locationPanel->contentLayout()->addWidget(folderIcon, 0, Qt::AlignVCenter);
  auto *locationLabel = new QLabel(QStringLiteral("Media folder"), locationPanel);
  CommonUi::setTextStyle(
      locationLabel, {CommonUi::ColorRole::SecondaryText, CommonUi::FontScale::Xxs, true});
  locationPanel->contentLayout()->addWidget(locationLabel);
  locationPanel->addDivider();
  auto *locationValue = new QLabel(QStringLiteral("~/Videos"), locationPanel);
  CommonUi::setTextStyle(locationValue, CommonUi::TextStyles::Caption);
  locationPanel->contentLayout()->addWidget(locationValue, 1);
  locationPanel->contentLayout()->addWidget(
      makePanelButton(QStringLiteral("Browse"), CommonUi::Icons::openFolder(), locationPanel));
  panelGroupLayout->addWidget(locationPanel);

  auto *actionsPanel = new CommonUi::InsetPanel(panelGroup);
  actionsPanel->contentLayout()->addWidget(
      makePanelButton(QStringLiteral("Refresh"), CommonUi::Icons::refresh(), actionsPanel));
  actionsPanel->addDivider();
  actionsPanel->contentLayout()->addWidget(
      makePanelButton(QStringLiteral("Rebuild index"), CommonUi::Icons::fastIndex(),
                      actionsPanel));
  actionsPanel->addDivider();
  actionsPanel->contentLayout()->addWidget(
      makePanelButton(QStringLiteral("Settings"), CommonUi::Icons::settings(), actionsPanel));
  panelGroupLayout->addWidget(actionsPanel);
  rightLayout->addWidget(panelGroup);

  rightScroll->setWidget(rightContainer);
  splitter->addWidget(rightScroll);

  splitter->setSizes({600, 680});
  layout->addWidget(splitter, 1);
}
