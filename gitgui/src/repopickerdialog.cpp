#include "repopickerdialog.h"
#include <common-qt/ui.h>

#include "gitquery.h"


#include <common-qt/widgets.h>

RepoPickerDialog::RepoPickerDialog(const QStringList &repositories, QWidget *parent)
    : QDialog(parent), m_repositories(repositories) {
  setWindowTitle(QStringLiteral("Open Git Repository"));
  setModal(true);
  setMinimumSize(560, 360);
  resize(680, 440);

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(12, 12, 12, 12);
  layout->setSpacing(8);

  auto *label = new QLabel(QStringLiteral("Choose a previously opened repository:"), this);
  layout->addWidget(label);

  m_list = new QListWidget(this);
  m_list->setObjectName(QStringLiteral("repositoryList"));
  m_list->setAlternatingRowColors(true);
  m_list->setSelectionMode(QAbstractItemView::SingleSelection);
  for (const QString &repository : m_repositories) {
    auto *item = new QListWidgetItem(repository, m_list);
    item->setToolTip(repository);
  }
  layout->addWidget(m_list, 1);

  auto *buttonRow = new QHBoxLayout();
  buttonRow->setSpacing(8);

  auto *browseButton = new QPushButton(QStringLiteral("Open other…"), this);
  browseButton->setObjectName(QStringLiteral("browseRepoButton"));
  connect(browseButton, &QPushButton::clicked, this, &RepoPickerDialog::browseForRepository);
  buttonRow->addWidget(browseButton);
  buttonRow->addStretch(1);

  auto *cancelButton = new QPushButton(QStringLiteral("Cancel"), this);
  connect(cancelButton, &QPushButton::clicked, this, &QDialog::reject);
  buttonRow->addWidget(cancelButton);

  m_openButton = new QPushButton(QStringLiteral("Open"), this);
  m_openButton->setObjectName(QStringLiteral("openRepoButton"));
  m_openButton->setDefault(true);
  connect(m_openButton, &QPushButton::clicked, this, &RepoPickerDialog::openSelectedRepository);
  buttonRow->addWidget(m_openButton);

  layout->addLayout(buttonRow);

  connect(m_list, &QListWidget::itemDoubleClicked, this,
          [this](QListWidgetItem *) { openSelectedRepository(); });
  connect(m_list, &QListWidget::currentRowChanged, this,
          [this](int row) { m_openButton->setEnabled(row >= 0 && row < m_repositories.size()); });
  connect(m_list, &QListWidget::itemSelectionChanged, this,
          [this]() { m_openButton->setEnabled(!selectedRepository().isEmpty()); });

  if (!m_repositories.isEmpty()) {
    m_list->setCurrentRow(0);
  }
  m_openButton->setEnabled(!m_repositories.isEmpty());
}

QString RepoPickerDialog::selectedRepository() const {
  if (!m_list) {
    return QString();
  }
  const QListWidgetItem *item = m_list->currentItem();
  return item ? item->text() : QString();
}

void RepoPickerDialog::selectRepository(const QString &repositoryPath) {
  const int existing = m_repositories.indexOf(repositoryPath);
  if (existing >= 0) {
    m_list->setCurrentRow(existing);
    return;
  }

  m_repositories.prepend(repositoryPath);
  m_list->insertItem(0, repositoryPath);
  m_list->setCurrentRow(0);
}

void RepoPickerDialog::openSelectedRepository() {
  const QString repository = selectedRepository();
  if (repository.isEmpty()) {
    return;
  }
  if (!QFileInfo::exists(repository)) {
    CommonUi::showWarning(this, QStringLiteral("Repository unavailable"),
                         QStringLiteral("'%1' no longer exists.").arg(repository));
    return;
  }
  accept();
}

void RepoPickerDialog::browseForRepository() {
  const QString start = selectedRepository().isEmpty() ? QDir::homePath() : selectedRepository();
  const QString directory = QFileDialog::getExistingDirectory(
      this, QStringLiteral("Select Git Repository Directory"), start);
  if (directory.isEmpty()) {
    return;
  }

  const QString root = GitQuery::findRepositoryRoot(directory);
  if (root.isEmpty()) {
    CommonUi::showWarning(this, QStringLiteral("Not a Git repository"),
                         QStringLiteral("'%1' is not inside a git repository.").arg(directory));
    return;
  }

  selectRepository(root);
  accept();
}

QString RepoPickerDialog::pickRepository(const QStringList &repositories, QWidget *parent,
                                         bool *accepted) {
  RepoPickerDialog dialog(repositories, parent);
  const int result = dialog.exec();
  if (accepted) {
    *accepted = result == QDialog::Accepted;
  }
  return result == QDialog::Accepted ? dialog.selectedRepository() : QString();
}
