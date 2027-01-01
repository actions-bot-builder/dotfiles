#pragma once

#include "core/anilistmodels.h"
#include "core/models.h"
#include "catalogue/openlibraryclient.h"
#include <common-qt/tab_widget.h>

#include <QCheckBox>
#include <QDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QPushButton>
#include <QSpinBox>

#include <functional>
#include <optional>

// Dialog for adding movies, shows, books and games to the watchlist.

class CatalogueController;

class QKeyEvent;

namespace CommonUi {
template <typename T> class AsyncSearchPickerWidget;
class TagChipEditor;
}

class AddShowDialog : public QDialog {
  Q_OBJECT
public:
  explicit AddShowDialog(CatalogueController *catalogue, const QStringList &availableTags,
                         QWidget *parent = nullptr);

  /// `format` selects the corresponding media tab before running the query.
  void setPredefinedQuery(const QString &query, const QString &preferredImdbId = QString(),
                          const QString &format = QString());

  /// Relabels the window and its accept button for another use of the same
  /// search ("Set poster" / "Use this cover"); the picked result is then the
  /// caller's to act on rather than something to add.
  void setPurpose(const QString &title, const QString &acceptLabel);

  /// Keeps the dialog open after a successful add and clears the per-item
  /// options, so several titles can be added from one search session.
  void setKeepOpenAfterAdd(bool keepOpen) { m_keepOpenAfterAdd = keepOpen; }
  bool keepOpenAfterAdd() const { return m_keepOpenAfterAdd; }
  bool hasAddedItems() const { return m_hasAddedItems; }

  QString selectedImdbId() const { return m_chosenId; }
  QString selectedTitle() const { return m_chosenTitle; }
  MediaItem selectedItem() const { return m_selectedItem; }
  std::optional<quint32> initialSeason() const;
  bool isMovie() const;
  bool isAlreadyWatched() const;
  bool isBacklog() const;
  bool isIgnored() const;
  QString initialNotes() const;
  QStringList initialTags() const { return m_selectedTags; }

signals:
  void itemAdded(const MediaItem &item, bool alreadyWatched);

protected:
  bool eventFilter(QObject *obj, QEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;

private slots:
  void onSearchResults(const QList<ImdbSearchResult> &results);
  void onMovieToggled(bool checked);
  void onAddClicked();
  void showContextMenu(const QPoint &pos);

private:
  enum class Kind { Video, Book, Manga, Novel, Game };

  /// One row of the picker: the media entry plus the line the list shows under
  /// its title and the artwork URL to fetch when no cached poster exists.
  struct Candidate {
    MediaItem item;
    QString subtitle;
    QString posterUrl;
  };

  void setupUi();
  Kind currentKind() const;
  QLineEdit *activeSearchInput() const;
  QWidget *createSearchTab(Kind kind, const QString &placeholder);
  void queryCurrentKind(const QString &query, std::function<void(QList<Candidate>, QString)> done);
  QList<Candidate> candidatesFromImdbResults(const QList<ImdbSearchResult> &results) const;
  QString preferredImdbKey() const;
  void onSelectionChanged(const Candidate *candidate);
  void resetFormForNextAdd();
  void reloadActiveTab();
  /// Moves the Movie tick to `movie` without recording it as a user override.
  void applyMovieCheck(bool movie);

  CatalogueController *m_catalogue = nullptr;
  QStringList m_availableTags;
  QStringList m_selectedTags;

  CommonUi::TabWidget *m_tabs = nullptr;
  QLineEdit *m_searchInput = nullptr;
  QList<QLineEdit *> m_searchInputs;
  QLineEdit *m_bookSearchInput = nullptr;
  QLineEdit *m_mangaSearchInput = nullptr;
  QLineEdit *m_novelSearchInput = nullptr;
  QLineEdit *m_gameSearchInput = nullptr;
  CommonUi::AsyncSearchPickerWidget<Candidate> *m_picker = nullptr;
  QCheckBox *m_movieCheck = nullptr;
  QCheckBox *m_backlogCheck = nullptr;
  QCheckBox *m_ignoreCheck = nullptr;
  QCheckBox *m_watchedCheck = nullptr;
  QSpinBox *m_seasonSpin = nullptr;
  QLineEdit *m_notesInput = nullptr;
  QLabel *m_progressLabel = nullptr;

  CommonUi::TagChipEditor *m_tagsEditor = nullptr;

  QPushButton *m_addBtn = nullptr;

  QString m_chosenId;
  QString m_chosenTitle;
  MediaItem m_selectedItem;
  QString m_preferredImdbId;
  /// The user's explicit Movie tick for the current result; empty means the
  /// result's own medium decides. A stale tick must never downgrade a film to
  /// a series on add.
  std::optional<bool> m_movieOverride;
  bool m_syncingMovieCheck = false;
  bool m_keepOpenAfterAdd = false;
  bool m_hasAddedItems = false;
};
