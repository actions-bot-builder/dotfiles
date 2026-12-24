#pragma once

#include "bookmarks/import/bookmarkcandidates.h"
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

// Dialog for choosing files to import as bookmarks.

namespace CommonUi {
class MediaHeaderPanel;
class TagChipEditor;
}
class CatalogueController;
class WatchlistClient;
class BookmarkService;
class BookmarkImportController;

class BookmarkImportDialog : public QDialog {
  Q_OBJECT
public:
  BookmarkImportDialog(const QString &bookmarksPath, const QStringList &scanFolders,
                       const QSet<QString> &existingImdbIds, const QStringList &availableTags,
                       CatalogueController *catalogue, QWidget *parent = nullptr,
                       QSet<QString> ignoredImdbIds = {},
                       WatchlistClient *client = nullptr,
                       BookmarkService *bookmarkService = nullptr);

  int candidateCount() const;
  bool isCandidateIgnored(const QString &imdbId) const;
  void toggleIgnoreCandidate(const QString &imdbId);
  QSet<QString> ignoredImdbIds() const;
  QMenu *createContextMenu(int row);
  QString cachedSynopsis(const QString &imdbId) const;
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
  void onCandidatesChanged(const QString &targetImdbId);
  void onImportCompleted(const QString &imdbId);
  void onPosterLoaded(const QString &imdbId, const QPixmap &pixmap);
  void onSynopsisReady(const QString &imdbId, const QString &synopsis);
  void onCandidateTagsUpdated(const QString &imdbId, const QStringList &tags);
  void deleteSelectedSource();
  void addChromeBookmark();
  void showContextMenu(const QPoint &pos);

private:
  void setupUi();
  std::optional<BookmarkSourceIdentity> selectedSource() const;
  void repopulateList(const QString &targetImdbId = QString());
  void selectCandidateRow(int row, int scrollPosition);
  void removeImportedCandidate(const QString &imdbId);
  void resetImportInputs();
  void resetDetailsView(const QString &placeholder);
  void updatePosterDisplay(const QPixmap &pm);
  /// Shows the cached synopsis or asks the controller to resolve the preview.
  void fetchCandidatePreview(const QString &imdbId);

  CatalogueController *m_catalogue = nullptr;
  BookmarkImportController *m_controller = nullptr;
  QStringList m_availableTags;
  QStringList m_selectedTags;
  bool m_isImporting = false;
  bool m_isRemoving = false;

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
