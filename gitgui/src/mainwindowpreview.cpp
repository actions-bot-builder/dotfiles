#include "mainwindow.h"

#include "diffview.h"
#include "fileeditorpane.h"
#include "imagediffview.h"

#include <common-qt/ui.h>
#include <common-qt/widgets.h>

#include <QStackedWidget>
#include <QTabBar>

void MainWindow::updatePreview() {
  cancelPendingImageDiff();
  m_fileTitleLabel->setTextFormat(Qt::PlainText);
  const QList<GitItem> items = validSelectedItems();
  const std::optional<GitCommitGroup> group =
      m_coalesceByCommit ? currentCommitGroup() : std::nullopt;
  if (items.isEmpty() || (m_coalesceByCommit && !group)) {
    m_fileTitleLabel->setText(QStringLiteral("No file selected"));
    m_fileTitleLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_fileTitleLabel->unsetCursor();
    m_fileTitleLabel->setToolTip(QString());
    m_commitInfoLabel->clear();
    if (m_commitFilesButton) {
      m_commitFilesButton->hide();
    }
    m_previewPane->clear();
    if (m_viewMode == ViewMode::Content) {
      // An empty selection (no results, or a filter that matched nothing) must
      // not take the user's open tabs away.
      if (m_editorPane) {
        m_editorPane->hide();
      }
      if (m_previewPane) {
        m_previewPane->hide();
      }
      if (m_diffView) {
        m_diffView->hide();
      }
      if (m_imageDiffView) {
        m_imageDiffView->hide();
      }
      showCommitContentTabs({});
      m_toggleModeBtn->setEnabled(false);
      m_editFileBtn->setEnabled(true);
      QWidget *tab = currentFileTab();
      m_copyContentBtn->setEnabled(tab && m_fileTabStates.value(tab).hasItem);
      updateEditorChrome();
      return;
    }
    hideCommitContentTabs();
    if (m_editorPane && m_viewMode == ViewMode::Edit && keepsEditorBuffer()) {
      // No row is selected, but the editor still holds edits that exist nowhere
      // else: keep the buffer (and the file it belongs to) on screen instead of
      // hiding it behind "No file selected".
      if (m_previewPane) {
        m_previewPane->hide();
      }
      if (m_diffView) {
        m_diffView->hide();
      }
      if (m_imageDiffView) {
        m_imageDiffView->hide();
      }
      m_editorPane->show();
      m_toggleModeBtn->setEnabled(false);
      m_editFileBtn->setEnabled(true);
      m_copyContentBtn->setEnabled(false);
      showHeaderForEditorBuffer(QDir::cleanPath(m_editorPane->filePath()), {});
      return;
    }
    if (m_editorPane) {
      m_editorPane->hide();
    }
    if (m_imageDiffView) {
      m_imageDiffView->hide();
    }
    if (m_diffView) {
      m_diffView->hide();
    }
    if (m_previewPane) {
      m_previewPane->show();
    }
    setDetailActionsVisible(true);
    m_toggleModeBtn->setEnabled(false);
    m_editFileBtn->setEnabled(m_viewMode == ViewMode::Edit);
    m_copyContentBtn->setEnabled(false);
    return;
  }

  m_toggleModeBtn->setEnabled(true);
  m_copyContentBtn->setEnabled(true);
  m_editFileBtn->setEnabled(true);

  const GitItem &primary = items.first();
  QStringList uniquePaths;
  for (const GitItem &entry : items) {
    if (!uniquePaths.contains(entry.filePath)) {
      uniquePaths.append(entry.filePath);
    }
  }

  const QString mutedColor = CommonUi::themeColor(CommonUi::ColorRole::SecondaryText).name();
  const QString whitishColor = CommonUi::themeColor(CommonUi::ColorRole::PrimaryText).name();

  if (m_commitFilesButton) {
    m_commitFilesButton->hide();
  }

  if (m_coalesceByCommit && group) {
    const int selectedGroups = m_validEndRow - m_validStartRow + 1;
    m_fileTitleLabel->setText(group->commitSubject.isEmpty() ? group->commitAbbrev
                                                             : group->commitSubject);
    // The file count is its own control: a click lists every path in the
    // selection, where the old plain text could only be selected by hand.
    if (m_commitFilesButton) {
      m_commitFilesButton->setText(items.size() == 1
                                       ? QStringLiteral("1 file")
                                       : QStringLiteral("%1 files").arg(items.size()));
      m_commitFilesButton->show();
    }
    const QString extraLine =
        selectedGroups > 1
            ? QStringLiteral("<br/><span style=\"color:%1;\">%2 commits selected</span>")
                  .arg(mutedColor)
                  .arg(selectedGroups)
            : QString();
    if (group->workingTree) {
      m_commitInfoLabel->setText(
          QStringLiteral("<span style=\"color:%1;\">Not committed yet: staged and unstaged "
                         "changes compared with HEAD</span>%2")
              .arg(mutedColor, extraLine));
    } else {
      m_commitInfoLabel->setText(
          QStringLiteral("<span style=\"color:%1;\">Commit %2 by %3 on %4</span>%5")
              .arg(mutedColor, group->commitHash.toHtmlEscaped(), group->author.toHtmlEscaped(),
                   group->commitDate.toHtmlEscaped(), extraLine));
    }
  } else if (uniquePaths.size() == 1) {
    m_fileTitleLabel->setText(uniquePaths.first());
  } else {
    m_fileTitleLabel->setText(uniquePaths.join(QStringLiteral(", ")));
  }

  if (!m_coalesceByCommit && items.size() == 1 && primary.workingTree) {
    m_commitInfoLabel->setText(
        QStringLiteral("<span style=\"color:%1;\">Not committed yet: staged and unstaged "
                       "changes compared with HEAD</span>")
            .arg(mutedColor));
  } else if (!m_coalesceByCommit && items.size() == 1) {
    m_commitInfoLabel->setText(
        QStringLiteral("<span style=\"color:%1;\">Commit %2 by %3 on %4</span><br/>"
                       "<span style=\"color:%5;\">%6</span>")
            .arg(mutedColor, primary.commitHash.toHtmlEscaped(), primary.author.toHtmlEscaped(),
                 primary.commitDate.toHtmlEscaped(), whitishColor,
                 primary.commitSubject.toHtmlEscaped()));
  } else if (!m_coalesceByCommit) {
    const GitItem &oldest = items.last();
    QStringList commitSubjects;
    for (const GitItem &entry : items) {
      const QString line = QStringLiteral("• %1").arg(entry.commitSubject.toHtmlEscaped());
      if (!commitSubjects.contains(line)) {
        commitSubjects.append(line);
      }
      if (commitSubjects.size() >= 4) {
        if (items.size() > 4) {
          commitSubjects.append(QStringLiteral("…"));
        }
        break;
      }
    }
    const QString summaryPrefix = m_viewMode == ViewMode::Content
                                      ? QStringLiteral("Content of")
                                      : QStringLiteral("Combined diff across");
    m_commitInfoLabel->setText(
        QStringLiteral("<span style=\"color:%1;\">%2 %3 adjacent change(s) "
                       "(%4..%5, %6 .. %7)</span><br/>"
                       "<span style=\"color:%8;\">%9</span>")
            .arg(mutedColor, summaryPrefix)
            .arg(items.size())
            .arg(oldest.commitAbbrev.toHtmlEscaped(), primary.commitAbbrev.toHtmlEscaped(),
                 oldest.commitDate.toHtmlEscaped(), primary.commitDate.toHtmlEscaped(),
                 whitishColor, commitSubjects.join(QStringLiteral("<br/>"))));
  }

  bool anyExistsOnDisk = false;
  for (const QString &relPath : uniquePaths) {
    if (QFileInfo::exists(m_repoPath + QStringLiteral("/") + relPath)) {
      anyExistsOnDisk = true;
      break;
    }
  }
  if (anyExistsOnDisk && !m_coalesceByCommit && !uniquePaths.isEmpty()) {
    const QString linkColor = CommonUi::themeColor(CommonUi::ColorRole::PrimaryText).name();
    const QString title = m_fileTitleLabel->text().toHtmlEscaped();
    m_fileTitleLabel->setTextFormat(Qt::RichText);
    m_fileTitleLabel->setText(
        QStringLiteral("<a href=\"reveal\" style=\"color:%1; text-decoration:none;\">%2</a>")
            .arg(linkColor, title));
    m_fileTitleLabel->setTextInteractionFlags(Qt::TextBrowserInteraction);
    m_fileTitleLabel->setCursor(Qt::PointingHandCursor);
    m_fileTitleLabel->setToolTip(QStringLiteral("Reveal in file manager"));
  } else {
    m_fileTitleLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_fileTitleLabel->unsetCursor();
    m_fileTitleLabel->setToolTip(QString());
  }

  if (!m_invalidSelectedRows.isEmpty()) {
    m_statusMessage->setText(
        QStringLiteral("Excluded %1 non-adjacent selection(s); showing %2 adjacent change(s).")
            .arg(m_invalidSelectedRows.size())
            .arg(items.size()));
  } else if (m_coalesceByCommit && group && group->workingTree) {
    m_statusMessage->setText(QStringLiteral("Showing %1 uncommitted change(s).").arg(items.size()));
  } else if (m_coalesceByCommit && group) {
    m_statusMessage->setText(QStringLiteral("Showing commit %1: %2 file(s).")
                                 .arg(group->commitAbbrev)
                                 .arg(items.size()));
  } else if (items.size() > 1) {
    m_statusMessage->setText(
        m_viewMode == ViewMode::Content
            ? QStringLiteral("Showing content of %1 selected changes.").arg(items.size())
            : QStringLiteral("Showing combined diff of %1 adjacent changes.").arg(items.size()));
  } else if (!m_lastSearchStatus.isEmpty()) {
    m_statusMessage->setText(m_lastSearchStatus);
  }

  if (m_viewMode == ViewMode::Edit) {
    showEditorForSelection();
    // The editor may refuse to switch away from a dirty buffer. When it did,
    // the header set above describes the clicked row while the editor still
    // shows the older file: name the file that is actually on screen instead.
    const QString editorPath = m_editorPane && !m_editorPane->filePath().isEmpty()
                                   ? QDir::cleanPath(m_editorPane->filePath())
                                   : QString();
    const QString selectedPath = currentEditablePath();
    if (!editorPath.isEmpty() && QDir::cleanPath(selectedPath) != editorPath) {
      showHeaderForEditorBuffer(editorPath, items);
    }
    return;
  }
  if (m_editorPane) {
    m_editorPane->hide();
  }

  if (m_viewMode == ViewMode::Content) {
    // The file list and the editor tabs instead of one preview. The header (and
    // its Show content toggle) stays fixed above both.
    if (m_editorPane) {
      m_editorPane->hide();
    }
    if (m_previewPane) {
      m_previewPane->hide();
    }
    if (m_diffView) {
      m_diffView->hide();
    }
    if (m_imageDiffView) {
      m_imageDiffView->hide();
    }
    m_copyContentBtn->setEnabled(currentFileTab() != nullptr);
    showCommitContentTabs(items);
    return;
  }

  hideCommitContentTabs();
  setDetailActionsVisible(true);

  if (m_coalesceByCommit) {
    QStringList chunks;
    for (int row = m_validStartRow; row <= m_validEndRow; ++row) {
      const QString diff = commitDiffForGroup(m_commitGroups[row]);
      if (!diff.trimmed().isEmpty()) {
        chunks.append(diff);
      }
    }
    QString text = chunks.join(QStringLiteral("\n"));
    if (text.trimmed().isEmpty()) {
      text = QStringLiteral("/* No changes across the selected commits. */");
    }
    showDiffText(text);
    return;
  }

  if (items.size() == 1) {
    if (GitQuery::isImageFile(primary.filePath)) {
      ensureImageDiffQueue();
      const QString identity = primary.workingTree
                                   ? QStringLiteral("wt:") + primary.filePath
                                   : primary.commitHash + QLatin1Char(':') + primary.filePath;
      if (auto cached = m_imageDiffCache.get(identity)) {
        applyImageDiffResult(*cached);
        return;
      }
      if (m_imageDiffView) {
        m_imageDiffView->hide();
      }
      if (m_diffView) {
        m_diffView->show();
        m_diffView->setDiff(QStringLiteral("/* Loading image diff… */"), primary.filePath);
      }
      if (m_previewPane) {
        m_previewPane->hide();
      }
      if (m_imageDiffQueue) {
        ImageDiffRequest request;
        request.identity = identity;
        request.repositoryRoot = m_repoPath;
        request.item = primary;
        request.scope = WorkingTreeDiffScope::Combined;
        request.includeTextDiff = true;
        const quint64 generation = m_imageDiffQueue->startGeneration();
        m_activeImageDiffGeneration = generation;
        m_imageDiffQueue->submit(
            generation, request,
            [](const ImageDiffRequest &imageRequest, const auto &cancelled, const auto &) {
              if (cancelled->load()) {
                return ImageDiffLoadResult{};
              }
              return loadImageDiff(imageRequest, cancelled);
            });
      }
      return;
    }
    if (m_imageDiffView) {
      m_imageDiffView->hide();
    }

    QString text;
    if (primary.workingTree) {
      text = workingTreeDiffForItems({primary});
    } else {
      const QString cacheKey =
          QStringLiteral("diff:%1:%2").arg(primary.commitHash, primary.filePath);

      if (auto cached = m_diffCache.get(cacheKey)) {
        text = *cached;
      } else {
        QString err;
        text = GitQuery::getFileDiff(m_repoPath, primary, &err);
        if (!err.isEmpty()) {
          text = QStringLiteral("/* Error retrieving diff: %1 */").arg(err);
        }
        m_diffCache.insert(cacheKey, text);
      }
    }

    showDiffText(text, primary.filePath);
  } else {
    // An adjacent selection can cross the boundary between the uncommitted
    // rows and history: each side keeps its own kind of diff, then they join.
    QList<GitItem> workingItems;
    QList<GitItem> historyItems;
    for (const GitItem &entry : items) {
      (entry.workingTree ? workingItems : historyItems).append(entry);
    }

    QStringList chunks;
    if (!workingItems.isEmpty()) {
      chunks.append(workingTreeDiffForItems(workingItems));
    }
    if (m_imageDiffView) {
      m_imageDiffView->hide();
    }
    if (!historyItems.isEmpty()) {
      QString text;
      if (historyItems.size() == 1) {
        text = GitQuery::getFileDiff(m_repoPath, historyItems.first());
      } else {
        text = GitQuery::getCombinedFileDiff(m_repoPath, historyItems);
      }
      if (!text.trimmed().isEmpty()) {
        chunks.append(text);
      }
    }

    QString text = chunks.join(QStringLiteral("\n"));
    if (text.trimmed().isEmpty()) {
      text = QStringLiteral("/* No net changes across the selected changes. */");
    }
    showDiffText(text);
  }
}

void MainWindow::showDiffText(const QString &text, const QString &fallbackLabel) {
  if (m_previewPane) {
    m_previewPane->hide();
  }
  if (m_imageDiffView) {
    m_imageDiffView->hide();
  }
  if (!m_diffView) {
    return;
  }
  m_diffView->setDiff(text, fallbackLabel);
  m_diffView->show();
}

QString MainWindow::workingTreeDiffForItems(const QList<GitItem> &items) {
  QStringList chunks;
  for (const GitItem &item : items) {
    QString error;
    const QString diff = GitQuery::getWorkingTreeDiff(m_repoPath, item, &error);
    if (!error.isEmpty()) {
      chunks.append(QStringLiteral("/* Error retrieving working-tree diff: %1 */").arg(error));
    } else if (!diff.trimmed().isEmpty()) {
      chunks.append(diff);
    }
  }
  if (chunks.isEmpty()) {
    return QStringLiteral("/* No changes against HEAD. */");
  }
  return chunks.join(QStringLiteral("\n"));
}

QString MainWindow::commitDiffForGroup(const GitCommitGroup &group) {
  QStringList paths;
  for (const GitItem &item : group.files) {
    if (!item.filePath.isEmpty() && !paths.contains(item.filePath)) {
      paths.append(item.filePath);
    }
    if (!item.oldFilePath.isEmpty() && !paths.contains(item.oldFilePath)) {
      paths.append(item.oldFilePath);
    }
  }

  // Uncommitted diffs change with the files themselves, so they are never
  // cached under a hash (a working-tree group has no hash at all).
  const bool cacheable = !group.workingTree && !group.commitHash.isEmpty();
  const QString cacheKey =
      QStringLiteral("commit_diff:%1:%2").arg(group.commitHash, paths.join(QLatin1Char('|')));
  if (cacheable) {
    if (auto cached = m_diffCache.get(cacheKey)) {
      return *cached;
    }
  }

  QString error;
  QString text = GitQuery::getCommitDiff(m_repoPath, group.files, &error);
  if (!error.isEmpty()) {
    text = group.workingTree
               ? QStringLiteral("/* Error retrieving working-tree diff: %1 */").arg(error)
               : QStringLiteral("/* Error retrieving diff for commit %1: %2 */")
                     .arg(group.commitAbbrev, error);
  }
  if (cacheable) {
    m_diffCache.insert(cacheKey, text);
  }
  return text;
}
