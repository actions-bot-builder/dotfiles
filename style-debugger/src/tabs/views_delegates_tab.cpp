#include "tabs/views_delegates_tab.h"
#include <common-qt/ui.h>
#include "delegates.h"


#include <common-qt/widgets.h>
#include <QComboBox>
#include <QSortFilterProxyModel>
#include <QStyledItemDelegate>

namespace {

class StatusCellDelegate final : public QStyledItemDelegate {
public:
  using QStyledItemDelegate::QStyledItemDelegate;

  void updateEditorGeometry(QWidget *editor, const QStyleOptionViewItem &option,
                            const QModelIndex &) const override {
    // The column is sized for the combo box, which already pads its own label.
    editor->setGeometry(option.rect);
  }
};

}

ViewsDelegatesTab::ViewsDelegatesTab(QWidget *parent) : QWidget(parent) {
  setupUi();
}

void ViewsDelegatesTab::setupUi() {
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(8, 8, 8, 8);
  layout->setSpacing(6);

  auto *searchRow = new QHBoxLayout();
  auto *searchEdit =
      new CommonUi::SearchLineEdit(QStringLiteral("Filter items…"), this);
  searchRow->addWidget(searchEdit, 1);

  auto *viewModeBtn = new CommonUi::SmallButton(QStringLiteral("Switch view"), this);
  searchRow->addWidget(viewModeBtn);

  auto *copySelBtn = new CommonUi::SmallButton(QStringLiteral("Copy selection"), this);
  searchRow->addWidget(copySelBtn);
  layout->addLayout(searchRow);

  auto *splitter = new CommonUi::GripSplitter(Qt::Horizontal, this);

  // Column 1: list items
  auto *col1 = new QWidget(splitter);
  auto *col1Layout = new QVBoxLayout(col1);
  col1Layout->setContentsMargins(0, 0, 4, 0);
  col1Layout->addWidget(
      new QLabel(QStringLiteral("List items"), col1));

  m_listView1 = new QListView(col1);
  m_listView1->setSelectionMode(QAbstractItemView::ExtendedSelection);
  m_model1 = new QStandardItemModel(m_listView1);

  const struct {
    QString title;
    QString subtitle;
    QString trailing;
    bool pinned;
    bool error;
    bool dashed;
    bool secondLine;
    QColor swatch;
  } listItems[] = {
      {QStringLiteral("Media library"),
       QStringLiteral("~/Videos"),
       QStringLiteral("128 items"),
       false,
       false,
       false,
       true,
       {}},
      {QStringLiteral("Catalog provider"),
       QStringLiteral("External metadata"),
       QStringLiteral("API"),
       true,
       false,
       false,
       true,
       {}},
      {QStringLiteral("The Last Garden"),
       QStringLiteral("Poster not found"),
       QStringLiteral("ERROR"),
       false,
       true,
       false,
       true,
       {}},
      {QStringLiteral("Theme accent"), QStringLiteral("Blue palette token"),
       CommonUi::themeColor(CommonUi::ColorRole::Accent).name(), false, false, false, false,
       CommonUi::themeColor(CommonUi::ColorRole::Success)},
      {QStringLiteral("Recently added"),
       QStringLiteral("3 of 8 selected"),
       QStringLiteral("GROUP"),
       false,
       false,
       true,
       true,
       {}},
      {QStringLiteral("Pinned titles"),
       QStringLiteral("Always shown first"),
       QStringLiteral("PINNED"),
       true,
       false,
       false,
       false,
       {}},
  };

  for (const auto &item : listItems) {
    auto *stdItem = new QStandardItem(item.title);
    stdItem->setData(item.subtitle, CommonUi::SubtitleRole);
    stdItem->setData(item.trailing, CommonUi::TrailingTextRole);
    stdItem->setData(item.pinned, CommonUi::PinnedRole);
    stdItem->setData(item.error, CommonUi::ErrorRole);
    stdItem->setData(item.dashed, CommonUi::BorderDashedRole);
    stdItem->setData(item.secondLine, CommonUi::SubtitleOnSecondLineRole);
    stdItem->setData(item.secondLine ? 54 : 44, CommonUi::HeightRole);
    if (item.swatch.isValid()) {
      stdItem->setData(item.swatch, CommonUi::SwatchRole);
    } else {
      stdItem->setData(
          createSampleThumbnail(item.trailing,
                                CommonUi::themeColor(CommonUi::ColorRole::FocusedSurface)),
          CommonUi::ThumbnailRole);
      stdItem->setData(QSize(56, 36), CommonUi::ThumbnailSizeRole);
      stdItem->setData(QStringLiteral("NO THUMB"), CommonUi::PlaceholderTextRole);
    }
    m_model1->appendRow(stdItem);
  }

  // Same filtering contract as the PySide6 gallery: the search field hides
  // non-matching rows instead of only forwarding Up/Down/Enter.
  auto *filteredModel = new QSortFilterProxyModel(m_listView1);
  filteredModel->setSourceModel(m_model1);
  filteredModel->setFilterCaseSensitivity(Qt::CaseInsensitive);
  filteredModel->setFilterRole(Qt::DisplayRole);
  m_listView1->setModel(filteredModel);
  m_listView1->setItemDelegate(new CommonUi::StandardListItemDelegate(m_listView1));
  col1Layout->addWidget(m_listView1, 1);
  splitter->addWidget(col1);

  // Column 2: InteractiveCardDelegate & BaseCardDelegate
  auto *col2 = new QWidget(splitter);
  auto *col2Layout = new QVBoxLayout(col2);
  col2Layout->setContentsMargins(4, 0, 4, 0);
  col2Layout->addWidget(
      new QLabel(QStringLiteral("InteractiveCardDelegate && BaseCardDelegate:"), col2));

  m_listView2 = new QListView(col2);
  m_listView2->setMouseTracking(true);
  m_model2 = new QStandardItemModel(m_listView2);
  for (int i = 1; i <= 6; ++i) {
    auto *item = new QStandardItem(QStringLiteral("Media Card Entry %1").arg(i));
    m_model2->appendRow(item);
  }
  m_listView2->setModel(m_model2);
  auto *cardDelegate = new ShowcaseInteractiveDelegate(m_listView2);
  m_listView2->setItemDelegate(cardDelegate);
  connect(cardDelegate, &CommonUi::InteractiveCardDelegate::actionClicked, this,
          &ViewsDelegatesTab::onInteractiveAction);
  col2Layout->addWidget(m_listView2, 1);

  auto *baseCardList = new QListView(col2);
  auto *baseCardModel = new QStandardItemModel(baseCardList);
  for (int i = 1; i <= 3; ++i) {
    baseCardModel->appendRow(new QStandardItem(QStringLiteral("BaseCard Model Item #%1").arg(i)));
  }
  baseCardList->setModel(baseCardModel);
  baseCardList->setItemDelegate(new ShowcaseBaseCardDelegate(baseCardList));
  col2Layout->addWidget(baseCardList, 1);

  splitter->addWidget(col2);

  // Column 3: folders, items and editable cells
  auto *col3 = new QWidget(splitter);
  auto *col3Layout = new QVBoxLayout(col3);
  col3Layout->setContentsMargins(4, 0, 0, 0);
  col3Layout->addWidget(new QLabel(QStringLiteral("Folders and items"), col3));

  auto *tree = new QTreeWidget(col3);
  tree->setHeaderLabels(
      {QStringLiteral("Name"), QStringLiteral("Count"), QStringLiteral("Type")});
  tree->setAlternatingRowColors(false);

  auto *rootTree1 =
      new QTreeWidgetItem(tree, {QStringLiteral("Media library"), QStringLiteral("28 items"),
                                 QStringLiteral("Folder")});
  rootTree1->setIcon(0,
                     CommonUi::Icons::themeIcon({QStringLiteral("folder")}, QStyle::SP_DirIcon));
  auto *shows = new QTreeWidgetItem(
      rootTree1, {QStringLiteral("Shows"), QStringLiteral("21 items"), QStringLiteral("Folder")});
  shows->setIcon(0,
                 CommonUi::Icons::themeIcon({QStringLiteral("folder")}, QStyle::SP_DirIcon));
  auto *favorite = new QTreeWidgetItem(
      shows, {QStringLiteral("The Last Garden"), QStringLiteral("24 episodes"),
              QStringLiteral("Show")});
  favorite->setCheckState(0, Qt::Checked);
  new QTreeWidgetItem(rootTree1, {QStringLiteral("Movies"), QStringLiteral("7 items"),
                                  QStringLiteral("Folder")});
  rootTree1->setExpanded(true);
  shows->setExpanded(true);

  col3Layout->addWidget(tree, 1);

  col3Layout->addWidget(new QLabel(QStringLiteral("Editable table cells:"), col3));
  auto *table = new QTableWidget(4, 4, col3);
  table->setHorizontalHeaderLabels({QStringLiteral("ID"), QStringLiteral("Title"),
                                    QStringLiteral("Rating"), QStringLiteral("Status")});
  table->setItemDelegateForColumn(3, new StatusCellDelegate(table));
  table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
  table->verticalHeader()->setVisible(false);

  const struct {
    QString id;
    QString title;
    double score;
    QString status;
  } tableRows[] = {
      {QStringLiteral("tt01"), QStringLiteral("Example Series A"), 8.7, QStringLiteral("Running")},
      {QStringLiteral("tt02"), QStringLiteral("Example Movie: Part Two"), 8.6, QStringLiteral("Ended")},
      {QStringLiteral("tt03"), QStringLiteral("Example Series F"), 9.1,
       QStringLiteral("Completed")},
      {QStringLiteral("tt04"), QStringLiteral("Boring Film"), 4.8, QStringLiteral("Archived")},
  };

  const QStringList statuses{QStringLiteral("Running"), QStringLiteral("Ended"),
                             QStringLiteral("Completed"), QStringLiteral("Archived")};
  for (int r = 0; r < table->rowCount(); ++r) {
    table->setItem(r, 0, new QTableWidgetItem(tableRows[r].id));
    table->setItem(r, 1, new QTableWidgetItem(tableRows[r].title));

    auto *scoreItem = new QTableWidgetItem(QString::number(tableRows[r].score, 'f', 1));
    scoreItem->setForeground(Qt::white);
    scoreItem->setTextAlignment(Qt::AlignCenter);
    table->setItem(r, 2, scoreItem);

    auto *statusItem = new QTableWidgetItem(tableRows[r].status);
    statusItem->setFlags(statusItem->flags() & ~Qt::ItemIsEditable);
    table->setItem(r, 3, statusItem);

    auto *status = new QComboBox(table);
    status->addItems(statuses);
    status->setCurrentText(statusItem->text());
    connect(status, &QComboBox::currentTextChanged, table,
            [statusItem](const QString &value) { statusItem->setText(value); });
    table->setCellWidget(r, 3, status);
  }
  table->verticalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
  table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
  col3Layout->addWidget(table, 1);
  splitter->addWidget(col3);

  splitter->setSizes({400, 420, 500});
  layout->addWidget(splitter, 1);

  // Wire search controller and the proxy filter it drives.
  auto *searchController = new CommonUi::SearchListController(searchEdit, m_listView1, this);
  Q_UNUSED(searchController);
  connect(searchEdit, &CommonUi::SearchLineEdit::filterQueued, filteredModel,
          [searchEdit, filteredModel]() {
            filteredModel->setFilterFixedString(searchEdit->text());
          });

  connect(copySelBtn, &QPushButton::clicked, this, [this]() {
    CommonUi::ModelUtils::copySelectedRowsText(m_listView1, Qt::DisplayRole);
    emit statusMessage(QStringLiteral("Copied selected list rows to clipboard"));
  });

  connect(viewModeBtn, &QPushButton::clicked, this, [this]() {
    const bool isIcon = m_listView1->viewMode() == QListView::IconMode;
    m_listView1->setViewMode(isIcon ? QListView::ListMode : QListView::IconMode);
    emit statusMessage(
        QStringLiteral("Switched view mode to: %1").arg(!isIcon ? "IconMode" : "ListMode"));
  });
}

void ViewsDelegatesTab::onInteractiveAction(const QModelIndex &index, int actionId) {
  QString actionName;
  if (actionId == ShowcaseInteractiveDelegate::ActionPlay) {
    actionName = QStringLiteral("Play");
  } else if (actionId == ShowcaseInteractiveDelegate::ActionPin) {
    actionName = QStringLiteral("Pin");
  } else if (actionId == ShowcaseInteractiveDelegate::ActionDelete) {
    actionName = QStringLiteral("Delete");
  }
  emit statusMessage(QStringLiteral("Card action '%1' fired on row %2")
                         .arg(actionName, QString::number(index.row())));
}
