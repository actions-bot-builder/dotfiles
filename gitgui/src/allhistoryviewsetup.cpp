#include "allhistoryview.h"

#include "aggregategitdelegate.h"
#include "diffview.h"

#include <common-qt/button_group.h>
#include <common-qt/file_preview_pane.h>
#include <common-qt/search_bar.h>
#include <common-qt/search_highlighter.h>
#include <common-qt/small_button.h>
#include <common-qt/theme.h>
#include <common-qt/ui.h>
#include <common-qt/widgets.h>

#include <QComboBox>
#include <QHBoxLayout>
#include <QItemSelectionModel>
#include <QLabel>
#include <QPushButton>
#include <QSplitter>
#include <QStackedWidget>
#include <QTimer>
#include <QTreeView>
#include <QVBoxLayout>

namespace {

QString historySearchHelpHtml() {
  return QStringLiteral(R"HTML(
<style>
  body { font-size: @font-sm; }
  h3 { margin: 0 0 6px 0; font-size: @font-base; }
  table { border-spacing: 0 4px; }
  td:first-child { padding-right: 14px; white-space: nowrap; }
  code { font-family: monospace; }
</style>
<h3>Search across open repositories</h3>
<table>
  <tr><td><code>repo:dotfiles</code></td><td>limit results to a repository name or path</td></tr>
  <tr><td><code>src/**/*.cpp</code></td><td>match changed file paths</td></tr>
  <tr><td><code>message:fix</code></td><td>search commit messages</td></tr>
  <tr><td><code>diff:nullptr</code></td><td>search changed lines</td></tr>
</table>
<p>Filters combine. The result limit applies to each repository.</p>
)HTML");
}

QLabel *mutedLabel(const QString &text, QWidget *parent) {
  auto *label = new QLabel(text, parent);
  CommonUi::setStyleVariant(label, CommonUi::StyleVariant::Muted);
  return label;
}

} // namespace

void AllHistoryView::setupUi(const QString &initialPattern) {
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(8, 8, 8, 8);
  layout->setSpacing(8);

  auto *searchRow = new QHBoxLayout();
  auto *title = new QLabel(QStringLiteral("All history"), this);
  CommonUi::setTextStyle(title,
                         {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Md, true});
  searchRow->addWidget(title);

  m_searchBar = new CommonUi::SearchBar(this);
  m_searchBar->setObjectName(QStringLiteral("allHistorySearch"));
  m_searchBar->setPlaceholderText(
      QStringLiteral("Path, repo:name, message:fix, diff:needle…"));
  m_searchBar->setGrammarPrefixes(
      {QStringLiteral("repo:"), QStringLiteral("message:"), QStringLiteral("diff:")});
  m_searchBar->setHelpHtml(historySearchHelpHtml());
  // Dense metrics: the search field lines up with the small presentation
  // buttons beside it instead of setting a taller row.
  CommonUi::setCompact(m_searchBar);
  if (!initialPattern.isEmpty()) {
    m_searchBar->setText(initialPattern);
  }
  searchRow->addWidget(m_searchBar, 1);

  m_presentationButtons = new CommonUi::ButtonGroup(CommonUi::ButtonSize::S, this);
  m_presentationButtons->setObjectName(QStringLiteral("historyPresentationButtons"));
  m_presentationButtons->addButton(QStringLiteral("Grouped"), 0);
  m_presentationButtons->addButton(QStringLiteral("Timeline"), 1);
  m_presentationButtons->setCheckedId(0);
  connect(m_presentationButtons, &CommonUi::ButtonGroup::buttonClicked, this, [this](int id) {
    setPresentation(id == 1 ? Presentation::Timeline : Presentation::Grouped);
  });
  searchRow->addWidget(m_presentationButtons);

  m_seeChangesButton = new CommonUi::SmallButton(QStringLiteral("See all repo changes"), this);
  m_seeChangesButton->setObjectName(QStringLiteral("seeAllRepoChangesBtn"));
  CommonUi::setStyleVariant(m_seeChangesButton, CommonUi::StyleVariant::Muted);
  connect(m_seeChangesButton, &QPushButton::clicked, this,
          &AllHistoryView::seeAllRepositoryChangesRequested);
  searchRow->addWidget(m_seeChangesButton);
  layout->addLayout(searchRow);

  auto *filterRow = new QHBoxLayout();
  filterRow->setSpacing(8);
  filterRow->addWidget(mutedLabel(QStringLiteral("Status:"), this));
  m_diffFilterCombo = new QComboBox(this);
  m_diffFilterCombo->setObjectName(QStringLiteral("historyDiffFilterCombo"));
  m_diffFilterCombo->addItem(QStringLiteral("All"), QStringLiteral("ALL"));
  m_diffFilterCombo->addItem(QStringLiteral("Deleted (D)"), QStringLiteral("D"));
  m_diffFilterCombo->addItem(QStringLiteral("Added (A)"), QStringLiteral("A"));
  m_diffFilterCombo->addItem(QStringLiteral("Modified (M)"), QStringLiteral("M"));
  m_diffFilterCombo->addItem(QStringLiteral("Renamed (R)"), QStringLiteral("R"));
  filterRow->addWidget(m_diffFilterCombo);

  filterRow->addWidget(mutedLabel(QStringLiteral("Date:"), this));
  m_dateRangeCombo = new QComboBox(this);
  m_dateRangeCombo->setObjectName(QStringLiteral("historyDateRangeCombo"));
  m_dateRangeCombo->addItem(QStringLiteral("All time"), QString());
  m_dateRangeCombo->addItem(QStringLiteral("7 days"), QStringLiteral("7.days"));
  m_dateRangeCombo->addItem(QStringLiteral("30 days"), QStringLiteral("30.days"));
  m_dateRangeCombo->addItem(QStringLiteral("90 days"), QStringLiteral("90.days"));
  m_dateRangeCombo->addItem(QStringLiteral("6 months"), QStringLiteral("6.months"));
  m_dateRangeCombo->addItem(QStringLiteral("1 year"), QStringLiteral("1.year"));
  filterRow->addWidget(m_dateRangeCombo);

  filterRow->addWidget(mutedLabel(QStringLiteral("Limit per repository:"), this));
  m_maxCountCombo = new QComboBox(this);
  m_maxCountCombo->setObjectName(QStringLiteral("historyMaxCountCombo"));
  m_maxCountCombo->addItem(QStringLiteral("200"), 200);
  m_maxCountCombo->addItem(QStringLiteral("500"), 500);
  m_maxCountCombo->addItem(QStringLiteral("1000"), 1000);
  m_maxCountCombo->addItem(QStringLiteral("Unlimited"), 0);
  m_maxCountCombo->setCurrentIndex(1);
  filterRow->addWidget(m_maxCountCombo);

  m_coalesceButton = new QPushButton(QStringLiteral("Show per commit"), this);
  m_coalesceButton->setObjectName(QStringLiteral("historyCoalesceBtn"));
  m_coalesceButton->setToolTip(
      QStringLiteral("Collapse the file rows under each commit"));
  CommonUi::setStyleVariant(m_coalesceButton, CommonUi::StyleVariant::Muted);
  connect(m_coalesceButton, &QPushButton::clicked, this, [this]() {
    m_coalesceByCommit = !m_coalesceByCommit;
    m_coalesceButton->setText(m_coalesceByCommit ? QStringLiteral("Show per file")
                                                  : QStringLiteral("Show per commit"));
    startSearch();
  });
  filterRow->addWidget(m_coalesceButton);
  filterRow->addStretch(1);
  layout->addLayout(filterRow);

  auto *splitter = new QSplitter(Qt::Horizontal, this);
  m_treeView = new QTreeView(splitter);
  m_treeView->setObjectName(QStringLiteral("allHistoryTree"));
  m_treeView->setHeaderHidden(true);
  m_treeView->setRootIsDecorated(true);
  m_treeView->setUniformRowHeights(true);
  m_treeView->setSelectionMode(QAbstractItemView::SingleSelection);
  m_treeView->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_treeView->setAnimated(false);
  m_model = new AggregateGitModel(this);
  m_model->setResults({}, {}, AggregateGitModel::Presentation::GroupedHistory, false);
  m_treeView->setModel(m_model);
  m_delegate = new AggregateGitItemDelegate(this);
  m_treeView->setItemDelegate(m_delegate);

  m_highlighter = new CommonUi::SearchHighlighter(this);
  m_highlighter->setParser([](const QString &query) {
    const GitSearchQuery parsed = GitQuery::parseSearchQuery(query);
    CommonUi::SearchHighlightSet set;
    CommonUi::HighlightTerms paths;
    for (const QString &term : GitQuery::pathHighlightTerms(parsed.pathGlob)) {
      paths.append({term, false, {}});
    }
    CommonUi::HighlightTerms messages;
    for (const QString &term : parsed.messageTerms) {
      messages.append({term, false, {}});
    }
    CommonUi::HighlightTerms repositories;
    for (const QString &term : parsed.repositoryTerms) {
      repositories.append({term, false, {}});
    }
    set.fields.insert(QString::fromLatin1(CommonUi::SearchField::Title), paths + messages);
    set.fields.insert(QString::fromLatin1(CommonUi::SearchField::Subtitle), paths + repositories);
    return set;
  });
  m_highlighter->attach(m_searchBar);
  m_highlighter->attachView(m_treeView);
  m_delegate->setSearchHighlighter(m_highlighter);

  auto *details = new QWidget(splitter);
  auto *detailLayout = new QVBoxLayout(details);
  detailLayout->setContentsMargins(8, 0, 0, 0);
  detailLayout->setSpacing(6);
  auto *detailActions = new QHBoxLayout();
  m_diffButton = new QPushButton(QStringLiteral("Diff"), details);
  m_diffButton->setObjectName(QStringLiteral("historyDiffModeBtn"));
  m_contentButton = new QPushButton(QStringLiteral("Content"), details);
  m_contentButton->setObjectName(QStringLiteral("historyContentModeBtn"));
  m_diffButton->setCheckable(true);
  m_contentButton->setCheckable(true);
  m_diffButton->setChecked(true);
  m_openRepositoryButton = new QPushButton(QStringLiteral("Open in repository tab"), details);
  m_openRepositoryButton->setObjectName(QStringLiteral("openHistoryRepositoryBtn"));
  m_openRepositoryButton->setEnabled(false);
  CommonUi::setStyleVariant(m_diffButton, CommonUi::StyleVariant::Muted);
  CommonUi::setStyleVariant(m_contentButton, CommonUi::StyleVariant::Muted);
  CommonUi::setStyleVariant(m_openRepositoryButton, CommonUi::StyleVariant::Muted);
  detailActions->addWidget(m_diffButton);
  detailActions->addWidget(m_contentButton);
  detailActions->addStretch(1);
  detailActions->addWidget(m_openRepositoryButton);
  detailLayout->addLayout(detailActions);

  m_detailStack = new QStackedWidget(details);
  m_diffView = new DiffView(m_detailStack);
  m_contentPreview = new CommonUi::FilePreviewPane(m_detailStack);
  m_contentPreview->setHeaderVisible(false);
  m_detailStack->addWidget(m_diffView);
  m_detailStack->addWidget(m_contentPreview);
  detailLayout->addWidget(m_detailStack, 1);

  splitter->addWidget(m_treeView);
  splitter->addWidget(details);
  splitter->setStretchFactor(0, 1);
  splitter->setStretchFactor(1, 2);
  layout->addWidget(splitter, 1);

  m_statusLabel = new QLabel(this);
  CommonUi::setStyleVariant(m_statusLabel, CommonUi::StyleVariant::Muted);
  layout->addWidget(m_statusLabel);

  connect(m_searchBar, &QLineEdit::textChanged, this, [this]() {
    m_searchDebounce->start();
  });
  connect(m_diffFilterCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          &AllHistoryView::startSearch);
  connect(m_dateRangeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          &AllHistoryView::startSearch);
  connect(m_maxCountCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          &AllHistoryView::startSearch);
  connect(m_treeView->selectionModel(), &QItemSelectionModel::currentChanged, this,
          [this](const QModelIndex &, const QModelIndex &) { updatePreview(); });
  connect(m_treeView, &QTreeView::doubleClicked, this, [this](const QModelIndex &index) {
    if (m_model->kindAt(index) == AggregateGitModel::ItemKind::File ||
        m_model->kindAt(index) == AggregateGitModel::ItemKind::Commit) {
      m_treeView->setCurrentIndex(index);
      openSelectedInRepositoryTab();
    }
  });
  connect(m_diffButton, &QPushButton::clicked, this,
          [this]() { setDetailMode(DetailMode::Diff); });
  connect(m_contentButton, &QPushButton::clicked, this,
          [this]() { setDetailMode(DetailMode::Content); });
  connect(m_openRepositoryButton, &QPushButton::clicked, this,
          &AllHistoryView::openSelectedInRepositoryTab);

  m_searchDebounce = new QTimer(this);
  m_searchDebounce->setSingleShot(true);
  m_searchDebounce->setInterval(180);
  connect(m_searchDebounce, &QTimer::timeout, this, &AllHistoryView::startSearch);
  m_refreshDebounce = new QTimer(this);
  m_refreshDebounce->setSingleShot(true);
  m_refreshDebounce->setInterval(150);
  connect(m_refreshDebounce, &QTimer::timeout, this,
          &AllHistoryView::drainPendingRefreshes);
}
