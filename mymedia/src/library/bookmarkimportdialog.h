#pragma once

#include "library/bookmarkcandidates.h"
#include "core/config.h"
#include "core/imdbapi.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QHash>
#include <QHBoxLayout>
#include <QList>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSet>
#include <QSpinBox>
#include <QString>
#include <QStringList>
#include <QtGlobal>

#include <optional>

namespace CommonUi {
class MediaHeaderPanel;
class TagChipEditor;
}
class WatchlistClient;
class BookmarkService;

class BookmarkImportDialog : public QDialog {
  Q_OBJECT
public:
  BookmarkImportDialog(const QString &bookmarksPath, const QStringList &scanFolders,
                       const QSet<QString> &existingImdbIds, const QStringList &availableTags,
                       ImdbApi *imdbApi, QWidget *parent = nullptr, Config *config = nullptr,
                       QSet<QString> ignoredImdbIds = {}, WatchlistClient *client = nullptr,
                       BookmarkService *bookmarkService = nullptr);

  int candidateCount() const { return m_candidates.size(); }
  bool isCandidateIgnored(const QString &imdbId) const;
  void toggleIgnoreCandidate(const QString &imdbId);
  QSet<QString> ignoredImdbIds() const { return m_ignoredImdbIds; }
  QMenu *createContextMenu(int row);
  QString cachedSynopsis(const QString &imdbId) const { return m_synopsisCache.value(imdbId); }
  QPlainTextEdit *notesInput() const { return m_notesInput; }

signals:
  void importShow(const QString &imdbId, const QString &title, std::optional<quint32> season,
                  bool isMovie, bool watched, const QString &notes, const QStringList &tags,
                  bool isIgnored = false);
  void ignoredIdsChanged(const QSet<QString> &ignoredIds);

protected:
  bool eventFilter(QObject *obj, QEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;

private slots:
  void onItemSelectionChanged();
  void onCandidateItemChanged(QListWidgetItem *item);
  void onImportClicked();
  /// Keeps the candidate (with the typed notes and choices) when the daemon
  /// refuses the create instead of dropping it as if it had been imported.
  void onItemAddCompleted(const QString &imdbId, bool success, bool offline, const QString &error);
  void onPosterLoaded(const QString &imdbId, const QPixmap &pixmap);
  void onBookmarkServiceChanged();
  void deleteSelectedSource();
  void addChromeBookmark();
  void showContextMenu(const QPoint &pos);

private:
  void setupUi();
  void loadBookmarks(const QString &path, const QStringList &scanFolders,
                     const QSet<QString> &existingIds);
  void refreshCandidates(const QString &targetImdbId = QString());
  std::optional<BookmarkSourceIdentity> selectedSource() const;
  void repopulateList(const QString &targetImdbId = QString());
  void selectCandidateRow(int row, int scrollPosition);
  void removeImportedCandidate(const QString &imdbId);
  void resetImportInputs();
  void saveIgnoredIds();
  void resetDetailsView(const QString &placeholder);
  void updatePosterDisplay(const QPixmap &pm);
  /// One daemon call resolves the synopsis, genres and poster of the
  /// selected bookmark, then caches the result for the next selection.
  void fetchCandidatePreview(const QString &imdbId);
  void updateSynopsisDisplay(const QString &imdbId, const QString &synopsis);
  void applyFetchedTags(const QString &imdbId, const QStringList &tags);

  ImdbApi *m_api;
  WatchlistClient *m_client = nullptr;
  BookmarkService *m_bookmarkService = nullptr;
  QString m_bookmarksPath;
  QStringList m_scanFolders;
  QSet<QString> m_existingImdbIds;
  QHash<QString, QString> m_synopsisCache;
  QSet<QString> m_pendingSynopsisIds;
  QSet<QString> m_appliedTagIds;
  QList<BookmarkCandidate> m_candidates;
  QStringList m_availableTags;
  QStringList m_selectedTags;
  QSet<QString> m_ignoredImdbIds;
  bool m_isImporting = false;
  bool m_isRemoving = false;
  /// Set while the daemon has not answered the create for this bookmark.
  QString m_awaitingImportId;
  bool m_awaitingImportWasIgnored = false;
  bool m_awaitingImportDeleteSource = false;
  std::optional<BookmarkSourceIdentity> m_awaitingImportSource;

  QListWidget *m_listWidget = nullptr;
  CommonUi::MediaHeaderPanel *m_posterPanel = nullptr;
  QPlainTextEdit *m_synopsisEdit = nullptr;
  QLineEdit *m_titleEdit = nullptr;
  QPlainTextEdit *m_notesInput = nullptr;
  QLabel *m_folderLabel = nullptr;
  QComboBox *m_sourceCombo = nullptr;

  QCheckBox *m_movieCheck = nullptr;
  QCheckBox *m_watchedCheck = nullptr;
  QCheckBox *m_ignoreCheck = nullptr;
  QCheckBox *m_deleteAfterImport = nullptr;
  QSpinBox *m_seasonSpin = nullptr;

  CommonUi::TagChipEditor *m_tagsEditor = nullptr;

  QPushButton *m_importBtn = nullptr;
  QPushButton *m_deleteSourceBtn = nullptr;
  QPushButton *m_addBookmarkBtn = nullptr;
  QPushButton *m_closeBtn = nullptr;
};
