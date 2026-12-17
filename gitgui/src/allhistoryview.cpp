#include "allhistoryview.h"

#include "aggregategitdelegate.h"
#include "gitquery.h"

#include <common-qt/button_group.h>
#include <common-qt/file_preview_pane.h>
#include <common-qt/search_bar.h>
#include <common-qt/search_highlighter.h>
#include <common-qt/ui.h>
#include <common-qt/widgets.h>

#include <QDir>
#include <QFileInfo>
#include <QItemSelectionModel>
#include <QStackedWidget>
#include <QThread>
#include <QTimer>
#include <QTreeView>

#include <functional>
#include <utility>

namespace {

QString canonicalRoot(const QString &repositoryRoot) {
  const QString canonical = QFileInfo(repositoryRoot).canonicalFilePath();
  return canonical.isEmpty() ? QDir::cleanPath(QFileInfo(repositoryRoot).absoluteFilePath())
                            : canonical;
}

QSet<QString> expandedIdentities(QTreeView *view, QAbstractItemModel *model) {
  QSet<QString> expanded;
  std::function<void(const QModelIndex &)> visit = [&](const QModelIndex &parent) {
    for (int row = 0; row < model->rowCount(parent); ++row) {
      const QModelIndex index = model->index(row, 0, parent);
      if (view->isExpanded(index)) {
        expanded.insert(index.data(AggregateGitModel::IdentityRole).toString());
      }
      visit(index);
    }
  };
  visit({});
  return expanded;
}

QSet<QString> allIdentities(QAbstractItemModel *model) {
  QSet<QString> identities;
  std::function<void(const QModelIndex &)> visit = [&](const QModelIndex &parent) {
    for (int row = 0; row < model->rowCount(parent); ++row) {
      const QModelIndex index = model->index(row, 0, parent);
      identities.insert(index.data(AggregateGitModel::IdentityRole).toString());
      visit(index);
    }
  };
  visit({});
  return identities;
}

} // namespace

AllHistoryView::AllHistoryView(const QString &initialPattern, QWidget *parent) : QWidget(parent) {
  setupUi(initialPattern);
  ensureQueue();
}

AllHistoryView::~AllHistoryView() {
  // The queue owns a thread pool, so it must be stopped explicitly: it is not
  // parented to the widget.
  if (m_searchQueue) {
    m_searchQueue->cancelAll();
    delete m_searchQueue;
    m_searchQueue = nullptr;
  }
}

void AllHistoryView::ensureQueue() {
  if (m_searchQueue) {
    return;
  }
  m_searchQueue = new CommonUi::JobQueue<GitSearchRequest, RepositoryHistoryResult>(
      this, qMax(1, qMin(4, QThread::idealThreadCount())));
  m_searchQueue->setHandlers(
      nullptr,
      [this](quint64 generation, const RepositoryHistoryResult &result) {
        if (generation == m_activeGeneration &&
            m_repositoryRoots.contains(canonicalRoot(result.repositoryRoot))) {
          applySearchResult(result);
        }
      },
      [this](quint64 generation) {
        if (generation != m_activeGeneration) {
          return;
        }
        m_activeGeneration = 0;
        if (!m_pendingRefreshRoots.isEmpty()) {
          m_refreshDebounce->start();
        } else {
          m_statusLabel->setText(
              QStringLiteral("%1 repository(s) · history search complete")
                  .arg(m_results.size()));
        }
      });
}

void AllHistoryView::setRepositories(const QStringList &repositoryRoots) {
  QStringList roots;
  for (const QString &root : repositoryRoots) {
    const QString canonical = canonicalRoot(root);
    if (!canonical.isEmpty() && !roots.contains(canonical)) {
      roots.append(canonical);
    }
  }
  if (roots == m_repositoryRoots) {
    return;
  }
  bool sameMembership = roots.size() == m_repositoryRoots.size();
  for (const QString &root : roots) {
    sameMembership = sameMembership && m_repositoryRoots.contains(root);
  }
  m_repositoryRoots = roots;
  if (sameMembership) {
    rebuildModel();
    return;
  }
  for (auto it = m_results.begin(); it != m_results.end();) {
    if (!m_repositoryRoots.contains(it.key())) {
      it = m_results.erase(it);
    } else {
      ++it;
    }
  }
  if (m_repositoryRoots.isEmpty()) {
    m_pendingRefreshRoots.clear();
    m_activeGeneration = 0;
    if (m_searchQueue) {
      m_searchQueue->cancelAll();
    }
    rebuildModel();
    m_statusLabel->setText(QStringLiteral("No repositories open"));
    return;
  }

  const GitSearchQuery query = GitQuery::parseSearchQuery(m_searchBar->text());
  QStringList missingRoots;
  for (const QString &root : m_repositoryRoots) {
    if (query.matchesRepository(root) && !m_results.contains(root)) {
      missingRoots.append(root);
    }
  }
  QSet<QString> pending;
  for (const QString &root : std::as_const(m_pendingRefreshRoots)) {
    if (m_repositoryRoots.contains(root) && query.matchesRepository(root) &&
        !missingRoots.contains(root)) {
      pending.insert(root);
    }
  }
  if (!missingRoots.isEmpty()) {
    rebuildModel();
    startSearchForRoots(missingRoots, false);
    m_pendingRefreshRoots = pending;
  } else {
    m_pendingRefreshRoots = pending;
    m_activeGeneration = 0;
    if (m_searchQueue) {
      m_searchQueue->cancelAll();
    }
    if (!m_pendingRefreshRoots.isEmpty()) {
      m_refreshDebounce->start();
    }
    rebuildModel();
  }
}

void AllHistoryView::refreshRepository(const QString &repositoryRoot) {
  const QString root = canonicalRoot(repositoryRoot);
  if (!m_repositoryRoots.contains(root) ||
      !GitQuery::parseSearchQuery(m_searchBar->text()).matchesRepository(root)) {
    return;
  }
  m_pendingRefreshRoots.insert(root);
  m_refreshDebounce->start();
}

void AllHistoryView::activateWithPayload(const QString &payload) {
  if (!payload.trimmed().isEmpty()) {
    m_searchBar->setText(payload.trimmed());
  }
  m_searchBar->setFocus();
  m_searchBar->selectAll();
}

GitSearchRequest AllHistoryView::currentRequest(const QString &repositoryRoot) const {
  return {repositoryRoot,
          GitQuery::parseSearchQuery(m_searchBar->text()),
          m_diffFilterCombo->currentData().toString(),
          m_dateRangeCombo->currentData().toString(),
          m_maxCountCombo->currentData().toInt(),
          m_coalesceByCommit};
}

void AllHistoryView::startSearch() {
  m_searchDebounce->stop();
  startSearchForRoots(m_repositoryRoots, true);
}

void AllHistoryView::startSearchForRoots(const QStringList &roots, bool clearResults) {
  ensureQueue();
  if (clearResults) {
    m_pendingRefreshRoots.clear();
    m_results.clear();
  }
  const GitSearchQuery query = GitQuery::parseSearchQuery(m_searchBar->text());
  QStringList matchingRoots;
  for (const QString &root : roots) {
    const QString canonical = canonicalRoot(root);
    if (m_repositoryRoots.contains(canonical) && query.matchesRepository(canonical) &&
        !matchingRoots.contains(canonical)) {
      matchingRoots.append(canonical);
    }
  }

  const quint64 generation = m_searchQueue->startGeneration();
  m_activeGeneration = generation;
  if (matchingRoots.isEmpty()) {
    m_activeGeneration = 0;
    m_searchQueue->cancelAll();
    rebuildModel();
    m_statusLabel->setText(m_repositoryRoots.isEmpty()
                               ? QStringLiteral("No repositories open")
                               : QStringLiteral("No repositories match repo: filter"));
    return;
  }

  rebuildModel();
  m_statusLabel->setText(
      QStringLiteral("Searching Git history in %1 repository(s)…").arg(matchingRoots.size()));
  for (const QString &root : matchingRoots) {
    const GitSearchRequest request = currentRequest(root);
    m_searchQueue->submit(
        generation, request,
        [](const GitSearchRequest &jobRequest, const auto &cancelled, const auto &) {
          RepositoryHistoryResult result;
          result.repositoryRoot = jobRequest.repoPath;
          result.result = GitQuery::executeHistorySearchRequest(jobRequest, cancelled);
          return result;
        });
  }
}

void AllHistoryView::drainPendingRefreshes() {
  if (m_activeGeneration != 0 || m_pendingRefreshRoots.isEmpty()) {
    return;
  }
  QStringList roots;
  for (const QString &root : std::as_const(m_pendingRefreshRoots)) {
    if (m_repositoryRoots.contains(root)) {
      roots.append(root);
    }
  }
  m_pendingRefreshRoots.clear();
  startSearchForRoots(roots, false);
}

void AllHistoryView::applySearchResult(const RepositoryHistoryResult &result) {
  const QString root = canonicalRoot(result.repositoryRoot);
  m_results.insert(root, result.result);
  rebuildModel();
}

void AllHistoryView::setPresentation(Presentation presentation) {
  if (m_presentation == presentation) {
    return;
  }
  m_presentation = presentation;
  rebuildModel();
}

void AllHistoryView::rebuildModel() {
  const GitSearchQuery query = GitQuery::parseSearchQuery(m_searchBar->text());
  QStringList visibleRoots;
  QHash<QString, GitSearchResult> visibleResults;
  for (const QString &root : m_repositoryRoots) {
    if (query.matchesRepository(root)) {
      visibleRoots.append(root);
      visibleResults.insert(root, m_results.value(root));
    }
  }

  const QString selectedIdentity =
      m_treeView->currentIndex().data(AggregateGitModel::IdentityRole).toString();
  const QSet<QString> expanded = expandedIdentities(m_treeView, m_model);
  const QSet<QString> existing = allIdentities(m_model);
  const auto presentation = m_presentation == Presentation::Grouped
                                ? AggregateGitModel::Presentation::GroupedHistory
                                : AggregateGitModel::Presentation::Timeline;
  m_model->setResults(visibleRoots, visibleResults, presentation, m_coalesceByCommit,
                      m_repositoryRoots);
  if (visibleRoots.isEmpty() && !m_repositoryRoots.isEmpty()) {
    m_model->setEmptyMessage(QStringLiteral("No repositories match repo: filter"));
  }

  std::function<void(const QModelIndex &)> restoreExpansion = [&](const QModelIndex &parent) {
    for (int row = 0; row < m_model->rowCount(parent); ++row) {
      const QModelIndex index = m_model->index(row, 0, parent);
      const auto kind = m_model->kindAt(index);
      const QString identity = index.data(AggregateGitModel::IdentityRole).toString();
      const bool defaultExpanded =
          kind == AggregateGitModel::ItemKind::Repository ||
          kind == AggregateGitModel::ItemKind::Section ||
          (!m_coalesceByCommit && kind == AggregateGitModel::ItemKind::Commit);
      if (expanded.contains(identity) ||
          (!existing.contains(identity) && defaultExpanded) ||
          (!m_hasTreeState && defaultExpanded)) {
        m_treeView->setExpanded(index, true);
      }
      restoreExpansion(index);
    }
  };
  restoreExpansion({});
  m_hasTreeState = true;

  const QModelIndex selected = m_model->indexForIdentity(selectedIdentity);
  if (selected.isValid()) {
    m_treeView->setCurrentIndex(selected);
  } else {
    updatePreview();
  }
}
