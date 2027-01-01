#include "catalogue/addshowdialog.h"
#include <common-qt/ui.h>
#include "app/styles.h"
#include "catalogue/cataloguecontroller.h"

#include <common-qt/preview_dialog.h>
#include <common-qt/text_utils.h>

#include <common-qt/widgets.h>

namespace {

QString firstNonEmpty(const QString &a, const QString &b) {
  return a.trimmed().isEmpty() ? b : a;
}

int tabIndexForAniListFormat(const QString &format) {
  // "BOOK" opens the OpenLibrary tab; the AniList formats pick their own.
  if (format.compare(QStringLiteral("BOOK"), Qt::CaseInsensitive) == 0) {
    return 1;
  }
  if (format.compare(QStringLiteral("NOVEL"), Qt::CaseInsensitive) == 0) {
    return 3;
  }
  if (format.compare(QStringLiteral("MANGA"), Qt::CaseInsensitive) == 0 ||
      format.compare(QStringLiteral("ONE_SHOT"), Qt::CaseInsensitive) == 0) {
    return 2;
  }
  return 0;
}

MediaItem bookCandidate(const BookSearchResult &book) {
  MediaItem item;
  item.id = book.id;
  item.type = QStringLiteral("book");
  item.title = book.title;
  item.creator = book.author;
  item.coverUrl = book.coverUrl;
  item.unitName = QStringLiteral("Page");
  if (book.firstPublishYear > 0) {
    item.releaseDate = QStringLiteral("%1-01-01").arg(book.firstPublishYear);
  }
  if (book.pageCount > 0) {
    item.totalUnits = static_cast<quint32>(book.pageCount);
  }
  return item;
}

QString bookSubtitle(const BookSearchResult &book) {
  QString subtitle = book.author;
  if (book.firstPublishYear > 0) {
    subtitle += QString("  •  %1").arg(book.firstPublishYear);
  }
  if (book.pageCount > 0) {
    subtitle += QString("  •  %1 pages").arg(book.pageCount);
  }
  return subtitle;
}

MediaItem aniListCandidate(const AniListMediaSearchResult &media, bool novel) {
  MediaItem item;
  item.id = media.id;
  item.type = novel ? QStringLiteral("novel") : QStringLiteral("manga");
  item.title = media.title;
  item.coverUrl = media.coverUrl;
  item.synopsis = CommonUi::Text::stripHtml(media.description);
  item.genres = media.genres;
  item.releaseDate = media.startDate;
  item.status = mediaStatusFromAniList(media.status);
  if (novel) {
    item.unitName = QStringLiteral("Volume");
    if (media.volumes > 0) {
      item.totalUnits = static_cast<quint32>(media.volumes);
    }
  } else {
    item.unitName = QStringLiteral("Chapter");
    if (media.chapters > 0) {
      item.totalUnits = static_cast<quint32>(media.chapters);
    }
  }
  return item;
}

QString aniListSubtitle(const AniListMediaSearchResult &media, bool novel) {
  QString subtitle = media.format;
  if (novel && media.volumes > 0) {
    subtitle += QString("  •  %1 volumes").arg(media.volumes);
  } else if (!novel && media.chapters > 0) {
    subtitle += QString("  •  %1 chapters").arg(media.chapters);
  }
  if (!media.startDate.isEmpty()) {
    subtitle += "  •  " + media.startDate.left(4);
  }
  return subtitle;
}

MediaItem gameCandidate(const GameSearchResult &game) {
  MediaItem item;
  item.id = game.id;
  item.type = QStringLiteral("game");
  item.title = game.title;
  item.creator = game.creator;
  item.coverUrl = game.coverUrl;
  item.synopsis = game.summary;
  item.genres = game.genres;
  item.releaseDate = game.releaseDate;
  return item;
}

QString gameSubtitle(const GameSearchResult &game) {
  QString subtitle = game.platforms.isEmpty() ? QString() : game.platforms.join(", ");
  if (!game.releaseDate.isEmpty()) {
    if (!subtitle.isEmpty()) {
      subtitle += "  •  ";
    }
    subtitle += game.releaseDate.left(4);
  }
  return subtitle;
}

}
AddShowDialog::AddShowDialog(CatalogueController *catalogue, const QStringList &availableTags,
                             QWidget *parent)
    : QDialog(parent), m_catalogue(catalogue), m_availableTags(availableTags) {
  setupUi();
  if (m_catalogue) {
    connect(m_catalogue, &CatalogueController::searchCompleted, this,
            &AddShowDialog::onSearchResults);
    connect(m_catalogue, &CatalogueController::searchFailed, this, [this](const QString &error) {
      if (currentKind() != Kind::Video) {
        return;
      }
      m_picker->clearResults();
      m_picker->setStatusText(QStringLiteral("Search failed: %1").arg(error));
    });
    connect(m_catalogue, &CatalogueController::posterLoaded, this,
            [this](const QString &id, const QPixmap &pm) { m_picker->applyThumbnail(id, pm); });
  }
  QTimer::singleShot(0, this, [this]() {
    if (QLineEdit *input = activeSearchInput()) {
      input->setFocus(Qt::OtherFocusReason);
      input->selectAll();
    }
  });
}

void AddShowDialog::setPredefinedQuery(const QString &query, const QString &preferredImdbId,
                                       const QString &format) {
  m_preferredImdbId = preferredImdbId.trimmed().toLower();
  if (m_tabs) {
    m_tabs->setCurrentIndex(tabIndexForAniListFormat(format));
  }
  // The caller may already know the medium (a related-titles row says
  // "movie"); show it while the search runs. The selected result replaces it
  // with its own medium once the answer lands.
  const QString cleanFormat = format.trimmed().toLower();
  if (cleanFormat == QStringLiteral("movie") || cleanFormat == QStringLiteral("tv")) {
    m_movieOverride = cleanFormat == QStringLiteral("movie");
    applyMovieCheck(m_movieOverride.value());
  }
  QLineEdit *input = activeSearchInput();
  if (!input) {
    return;
  }
  input->setText(m_preferredImdbId.isEmpty() ? query : m_preferredImdbId);
  input->setFocus(Qt::OtherFocusReason);
  input->selectAll();
  m_picker->setActiveSearchSource(input);
  m_picker->setPreferredKey(m_preferredImdbId);
  m_picker->searchNow();
}

void AddShowDialog::setPurpose(const QString &title, const QString &acceptLabel) {
  setWindowTitle(title);
  if (m_addBtn && !acceptLabel.isEmpty()) {
    m_addBtn->setText(acceptLabel);
  }
}

void AddShowDialog::setupUi() {
  auto *rootLayout = CommonUi::initDialog(this, QStringLiteral("Add to Watchlist"), 720, 620);

  m_tabs = new CommonUi::TabWidget(this);
  m_tabs->setObjectName("addMediaTabs");
  m_tabs->setDocumentMode(true);
  const int videoTab = m_tabs->addTab(createSearchTab(Kind::Video, QString()), "Movie / TV");
  m_tabs->setTabIcon(videoTab, CommonUi::Icons::video());
  const int bookTab = m_tabs->addTab(createSearchTab(Kind::Book, QString()), "Book");
  m_tabs->setTabIcon(bookTab, CommonUi::Icons::book());
  const int mangaTab = m_tabs->addTab(createSearchTab(Kind::Manga, QString()), "Manga");
  m_tabs->setTabIcon(mangaTab, CommonUi::Icons::manga());
  const int novelTab = m_tabs->addTab(createSearchTab(Kind::Novel, QString()), "Light Novel");
  m_tabs->setTabIcon(novelTab, CommonUi::Icons::book());
  const int gameTab = m_tabs->addTab(createSearchTab(Kind::Game, QString()), "Game");
  m_tabs->setTabIcon(gameTab, CommonUi::Icons::game());
  rootLayout->addWidget(m_tabs);

  m_picker = new CommonUi::AsyncSearchPickerWidget<Candidate>(this);
  m_picker->setObjectName(QStringLiteral("addMediaPicker"));
  m_picker->setEmptyText(QString());
  m_picker->setKeyExtractor([](const Candidate &candidate) { return candidate.item.id; });
  m_picker->setItemRenderer([](QListWidgetItem *item, const Candidate &candidate) {
    QString text = candidate.item.title;
    if (!candidate.subtitle.isEmpty()) {
      text += "\n" + candidate.subtitle;
    }
    if (!candidate.item.id.isEmpty()) {
      text += "  •  " + candidate.item.id;
    }
    item->setText(text);
    item->setData(Qt::UserRole, candidate.item.id);
  });
  m_picker->setThumbnailRequest([this](const Candidate &candidate, const QString &key) {
    if (key.isEmpty()) {
      return;
    }
    const QPixmap cached = m_catalogue ? m_catalogue->cachedPoster(key) : QPixmap();
    if (!cached.isNull()) {
      m_picker->applyThumbnail(key, cached);
    } else if (!candidate.posterUrl.isEmpty() && m_catalogue) {
      m_catalogue->fetchSearchPoster(key, candidate.posterUrl);
    }
  });
  m_picker->setSelectionHandler(
      [this](const Candidate *candidate) { onSelectionChanged(candidate); });
  m_picker->setActivatedHandler([this](const Candidate *candidate) {
    if (candidate) {
      onAddClicked();
    }
  });
  m_picker->setQueryHandler(
      [this](const QString &query, std::function<void(QList<Candidate>, QString)> done) {
        queryCurrentKind(query, std::move(done));
      });
  for (QLineEdit *input : std::as_const(m_searchInputs)) {
    m_picker->addSearchSource(input);
  }
  m_picker->setActiveSearchSource(activeSearchInput());
  m_picker->resultList()->installEventFilter(this);
  m_picker->resultList()->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(m_picker->resultList(), &QListWidget::customContextMenuRequested, this,
          &AddShowDialog::showContextMenu);
  rootLayout->addWidget(m_picker, 1);

  connect(m_tabs, &QTabWidget::currentChanged, this, [this](int) { reloadActiveTab(); });

  auto *optionsLayout = new QHBoxLayout();
  optionsLayout->setSpacing(12);

  m_movieCheck = new QCheckBox("Movie", this);
  m_movieCheck->setToolTip("Treat as a movie (disables TV season checks)");
  connect(m_movieCheck, &QCheckBox::toggled, this, &AddShowDialog::onMovieToggled);
  optionsLayout->addWidget(m_movieCheck);

  m_backlogCheck = new QCheckBox("Backlog", this);
  m_backlogCheck->setToolTip("Place in priority Backlog tier");
  optionsLayout->addWidget(m_backlogCheck);

  m_ignoreCheck = new QCheckBox("Ignore", this);
  m_ignoreCheck->setToolTip("Place at the bottom of the list as ignored");
  optionsLayout->addWidget(m_ignoreCheck);

  m_watchedCheck = new QCheckBox("Watched", this);
  m_watchedCheck->setToolTip("Mark this item completed when added");
  optionsLayout->addWidget(m_watchedCheck);

  m_progressLabel = new QLabel("Season:", this);
  optionsLayout->addWidget(m_progressLabel);

  m_seasonSpin = new QSpinBox(this);
  m_seasonSpin->setRange(0, 99999);
  m_seasonSpin->setValue(0);
  m_seasonSpin->setFixedWidth(80);
  optionsLayout->addWidget(m_seasonSpin);

  optionsLayout->addStretch(1);
  rootLayout->addLayout(optionsLayout);

  m_tagsEditor = new CommonUi::TagChipEditor(this);
  m_tagsEditor->setSuggestions(m_availableTags);
  m_tagsEditor->setTags(m_selectedTags);
  connect(m_tagsEditor, &CommonUi::TagChipEditor::tagsChanged, this,
          [this](const QStringList &tags) { m_selectedTags = tags; });
  rootLayout->addWidget(m_tagsEditor);

  m_notesInput = new QLineEdit(this);
  m_notesInput->setPlaceholderText(
      "Optional personal note (e.g. Recommended by Alex, stream on Max)…");
  rootLayout->addWidget(m_notesInput);

  auto *bottomLayout = new QHBoxLayout();
  bottomLayout->setSpacing(10);
  bottomLayout->addStretch(1);

  auto *cancelBtn = new QPushButton("Cancel", this);
  cancelBtn->setAutoDefault(false);
  connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
  bottomLayout->addWidget(cancelBtn);

  m_addBtn = new QPushButton("Add to Watchlist", this);
  m_addBtn->setDefault(true);
  m_addBtn->setAutoDefault(true);
  m_addBtn->setIcon(CommonUi::Icons::plus());
  CommonUi::setStyleVariant(m_addBtn, CommonUi::StyleVariant::Success);
  connect(m_addBtn, &QPushButton::clicked, this, &AddShowDialog::onAddClicked);
  bottomLayout->addWidget(m_addBtn);

  rootLayout->addLayout(bottomLayout);
}

QWidget *AddShowDialog::createSearchTab(Kind kind, const QString &placeholder) {
  auto *page = new QWidget(this);
  auto *layout = new QVBoxLayout(page);
  layout->setContentsMargins(8, 8, 8, 8);
  layout->setSpacing(6);

  auto *label = new QLabel(this);
  auto *input = new QLineEdit(this);
  m_searchInputs.append(input);

  switch (kind) {
  case Kind::Video:
    label->setText("Search IMDb Catalog (Series or Movies):");
    input->setPlaceholderText(firstNonEmpty(placeholder, "Enter title (e.g. Example Series A)…"));
    input->setObjectName("addMediaSearchVideo");
    m_searchInput = input;
    break;
  case Kind::Book:
    label->setText("Search OpenLibrary (physical or digital books):");
    input->setPlaceholderText(firstNonEmpty(placeholder, "Enter title or author (e.g. Example Movie)…"));
    input->setObjectName("addMediaSearchBook");
    m_bookSearchInput = input;
    break;
  case Kind::Manga:
    label->setText("Search AniList (manga and one-shots):");
    input->setPlaceholderText(firstNonEmpty(placeholder, "Enter manga title (e.g. Example Novel X)…"));
    input->setObjectName("addMediaSearchManga");
    m_mangaSearchInput = input;
    break;
  case Kind::Novel:
    label->setText("Search AniList (Japanese light novels):");
    input->setPlaceholderText(firstNonEmpty(placeholder, "Enter light novel title…"));
    input->setObjectName("addMediaSearchNovel");
    m_novelSearchInput = input;
    break;
  case Kind::Game:
    label->setText("Search IGDB (PC and console games):");
    input->setPlaceholderText(firstNonEmpty(placeholder, "Enter game title (e.g. Elden Ring)…"));
    input->setObjectName("addMediaSearchGame");
    m_gameSearchInput = input;
    break;
  }

  CommonUi::setStyleVariant(label, CommonUi::StyleVariant::Header);
  layout->addWidget(label);
  layout->addWidget(input);
  layout->addStretch(1);
  return page;
}

AddShowDialog::Kind AddShowDialog::currentKind() const {
  if (!m_tabs) {
    return Kind::Video;
  }
  switch (m_tabs->currentIndex()) {
  case 1:
    return Kind::Book;
  case 2:
    return Kind::Manga;
  case 3:
    return Kind::Novel;
  case 4:
    return Kind::Game;
  default:
    return Kind::Video;
  }
}

QLineEdit *AddShowDialog::activeSearchInput() const {
  switch (currentKind()) {
  case Kind::Book:
    return m_bookSearchInput;
  case Kind::Manga:
    return m_mangaSearchInput;
  case Kind::Novel:
    return m_novelSearchInput;
  case Kind::Game:
    return m_gameSearchInput;
  default:
    return m_searchInput;
  }
}

void AddShowDialog::reloadActiveTab() {
  m_picker->clearResults();
  QLineEdit *input = activeSearchInput();
  if (!input) {
    return;
  }
  m_picker->setActiveSearchSource(input);
  m_picker->setPreferredKey(m_preferredImdbId);
  input->setFocus();
  if (!input->text().trimmed().isEmpty()) {
    m_picker->searchNow();
  }
}

void AddShowDialog::queryCurrentKind(const QString &query,
                                     std::function<void(QList<Candidate>, QString)> done) {
  const Kind kind = currentKind();
  const QString term = query.trimmed();
  if (term.isEmpty()) {
    if (kind == Kind::Video) {
      m_picker->clearResults();
      return;
    }
    done({}, QString());
    return;
  }

  QPointer<AddShowDialog> guard(this);
  switch (kind) {
  case Kind::Video:
    if (!guard->m_catalogue) {
      done({}, QStringLiteral("Watchlist daemon is not running."));
      return;
    }
    guard->m_catalogue->searchImdb(
        term, [guard, kind, done](bool success, const QList<ImdbSearchResult> &results,
                                  const QString &error) {
          if (!guard || guard->currentKind() != kind) {
            return;
          }
          if (!success) {
            done({}, error.isEmpty() ? QStringLiteral("IMDb search failed") : error);
            return;
          }
          guard->m_picker->setPreferredKey(guard->preferredImdbKey());
          done(guard->candidatesFromImdbResults(results), QString());
        });
    return;
  case Kind::Book:
    if (!guard->m_catalogue) {
      done({}, QStringLiteral("Watchlist daemon is not running."));
      return;
    }
    guard->m_catalogue->searchBooks(
        term, [guard, kind, done](bool success, const QList<BookSearchResult> &results) {
          if (!guard || guard->currentKind() != kind) {
            return;
          }
          QList<Candidate> candidates;
          candidates.reserve(results.size());
          for (const BookSearchResult &book : results) {
            candidates.append(Candidate{bookCandidate(book), bookSubtitle(book), book.coverUrl});
          }
          const QString failure = success ? QString()
                                          : QStringLiteral("OpenLibrary search failed: %1")
                                                .arg(guard->m_catalogue->lastBookError());
          done(candidates, failure);
        });
    return;
  case Kind::Manga:
  case Kind::Novel: {
    if (!guard->m_catalogue || !guard->m_catalogue->hasClient()) {
      done({}, QStringLiteral("Watchlist daemon is not running."));
      return;
    }
    const bool novel = kind == Kind::Novel;
    guard->m_catalogue->searchReadingMedia(
        term, novel,
        [guard, kind, novel, done](bool success, const QList<AniListMediaSearchResult> &results) {
          if (!guard || guard->currentKind() != kind) {
            return;
          }
          QList<Candidate> candidates;
          candidates.reserve(results.size());
          for (const AniListMediaSearchResult &media : results) {
            candidates.append(Candidate{aniListCandidate(media, novel),
                                        aniListSubtitle(media, novel), media.coverUrl});
          }
          done(candidates, success ? QString() : QStringLiteral("AniList search failed"));
        });
    return;
  }
  case Kind::Game:
    if (!guard->m_catalogue || !guard->m_catalogue->hasClient()) {
      done({}, QStringLiteral("Watchlist daemon is not running."));
      return;
    }
    guard->m_catalogue->searchGames(term, [guard, kind, done](bool success,
                                                           const QList<GameSearchResult> &results) {
      if (!guard || guard->currentKind() != kind) {
        return;
      }
      QList<Candidate> candidates;
      candidates.reserve(results.size());
      for (const GameSearchResult &game : results) {
        candidates.append(Candidate{gameCandidate(game), gameSubtitle(game), game.coverUrl});
      }
      done(candidates, success
                           ? QString()
                           : QStringLiteral("IGDB search failed (is mytoolbox running with Twitch "
                                            "credentials?)"));
    });
    return;
  }
}

QList<AddShowDialog::Candidate>
AddShowDialog::candidatesFromImdbResults(const QList<ImdbSearchResult> &results) const {
  QList<Candidate> candidates;
  candidates.reserve(results.size());
  for (const auto &result : results) {
    MediaItem item;
    item.id = result.imdbId;
    item.type = result.isMovie ? QStringLiteral("movie") : QStringLiteral("tv");
    item.title = result.title;
    item.unitName = QStringLiteral("Season");

    QStringList parts;
    if (result.year > 0) {
      parts.append(QString::number(result.year));
    }
    const QString displayType = result.type.compare(QStringLiteral("feature"), Qt::CaseInsensitive) == 0
                                    ? QStringLiteral("Movie")
                                    : (result.type.isEmpty() ? QString() : result.type.left(1).toUpper() + result.type.mid(1));
    if (!displayType.isEmpty()) {
      parts.append(displayType);
    }
    if (!result.cast.isEmpty()) {
      parts.append(result.cast);
    }
    const QString details = parts.join(QStringLiteral(" · "));
    candidates.append(Candidate{item, details, result.imageUrl});
  }
  return candidates;
}

QString AddShowDialog::preferredImdbKey() const {
  if (!m_preferredImdbId.isEmpty()) {
    return m_preferredImdbId;
  }
  if (m_searchInput &&
      m_searchInput->text().trimmed().startsWith("tt", Qt::CaseInsensitive)) {
    return m_searchInput->text().trimmed().toLower();
  }
  return QString();
}

void AddShowDialog::onSearchResults(const QList<ImdbSearchResult> &results) {
  if (currentKind() != Kind::Video) {
    return;
  }
  m_picker->setResults(candidatesFromImdbResults(results), preferredImdbKey());
}

void AddShowDialog::onSelectionChanged(const Candidate *candidate) {
  const Kind kind = currentKind();
  const bool isVideo = kind == Kind::Video;
  m_movieCheck->setVisible(isVideo);
  m_seasonSpin->setVisible(isVideo || kind == Kind::Book || kind == Kind::Manga ||
                           kind == Kind::Novel);
  m_progressLabel->setVisible(m_seasonSpin->isVisible());

  m_movieOverride.reset();
  if (!candidate) {
    return;
  }
  if (isVideo) {
    applyMovieCheck(candidate->item.type == "movie");
  }
  m_progressLabel->setText(candidate->item.unitNameOrDefault() + ":");
  m_seasonSpin->setToolTip(QString("Current %1").arg(candidate->item.unitNameOrDefault()));
}

void AddShowDialog::onMovieToggled(bool checked) {
  if (!m_syncingMovieCheck) {
    m_movieOverride = checked;
  }
  // REGRESSION GUARD: Keep the "Season:" label disabled with its spinbox.
  m_progressLabel->setEnabled(!checked);
  m_seasonSpin->setEnabled(!checked);
  if (checked) {
    m_seasonSpin->setValue(0);
  }
}

void AddShowDialog::applyMovieCheck(bool movie) {
  m_syncingMovieCheck = true;
  m_movieCheck->setChecked(movie);
  m_syncingMovieCheck = false;
  m_progressLabel->setEnabled(!movie);
  m_seasonSpin->setEnabled(!movie);
  if (movie) {
    m_seasonSpin->setValue(0);
  }
}

bool AddShowDialog::isMovie() const {
  return m_movieCheck->isChecked();
}

bool AddShowDialog::isAlreadyWatched() const {
  return m_watchedCheck->isChecked();
}

bool AddShowDialog::isBacklog() const {
  return m_backlogCheck->isChecked();
}

bool AddShowDialog::isIgnored() const {
  return m_ignoreCheck->isChecked();
}

QString AddShowDialog::initialNotes() const {
  return m_notesInput->text().trimmed();
}

std::optional<quint32> AddShowDialog::initialSeason() const {
  if (currentKind() == Kind::Video && isMovie()) {
    return std::nullopt;
  }
  const int val = m_seasonSpin->value();
  if (val > 0) {
    return static_cast<quint32>(val);
  }
  return std::nullopt;
}

void AddShowDialog::onAddClicked() {
  const Candidate *candidate = m_picker ? m_picker->currentItem() : nullptr;
  if (!candidate) {
    return;
  }

  MediaItem item = candidate->item;
  if (item.id.trimmed().isEmpty() || item.title.trimmed().isEmpty()) {
    return;
  }
  if (item.type == "movie" || item.type == "tv") {
    // Only a tick the user made for this result may change the medium; the
    // result's own type is the fallback, so a film is never added as a series
    // because the tick was not refreshed in time.
    const bool movie = m_movieOverride.value_or(item.type == QStringLiteral("movie"));
    item.type = movie ? QStringLiteral("movie") : QStringLiteral("tv");
    item.unitName = QStringLiteral("Season");
    if (movie) {
      item.totalUnits = std::nullopt;
    }
  }

  if (const auto progress = initialSeason()) {
    item.progress = progress;
  }
  if (isAlreadyWatched()) {
    item.completedAt = initialWatchedAt(item);
    if (!item.progress.has_value() && item.totalUnits.has_value()) {
      item.progress = item.totalUnits;
    }
  }
  item.notes = initialNotes();
  item.tags = normalizeTags(m_selectedTags);
  item.isBacklog = isBacklog();
  item.isIgnored = isIgnored();

  const bool alreadyWatched = isAlreadyWatched();
  m_selectedItem = item;
  m_chosenId = item.id;
  m_chosenTitle = item.title;
  if (m_catalogue) {
    m_catalogue->promoteSearchPoster(item.id);
  }
  m_hasAddedItems = true;
  emit itemAdded(item, alreadyWatched);
  if (m_keepOpenAfterAdd) {
    resetFormForNextAdd();
    return;
  }
  accept();
}

void AddShowDialog::resetFormForNextAdd() {
  m_watchedCheck->setChecked(false);
  m_backlogCheck->setChecked(false);
  m_ignoreCheck->setChecked(false);
  m_seasonSpin->setValue(0);
  m_notesInput->clear();
  m_selectedTags.clear();
  m_tagsEditor->setTags({});
  m_chosenId.clear();
  m_chosenTitle.clear();
  m_selectedItem = MediaItem();
  m_movieOverride.reset();
  // Keep the search query and result list; re-sync the movie tick to the
  // still-selected result without carrying over the previous per-item tick.
  if (const Candidate *current = m_picker ? m_picker->currentItem() : nullptr) {
    onSelectionChanged(current);
  } else {
    applyMovieCheck(false);
    m_progressLabel->setEnabled(true);
    m_seasonSpin->setEnabled(true);
  }
}

void AddShowDialog::keyPressEvent(QKeyEvent *event) {
  if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
    if (m_picker->isSearchPending()) {
      m_picker->searchNow();
    }
    if (m_picker->currentRow() < 0 && m_picker->resultCount() > 0) {
      m_picker->setCurrentRow(0);
    }
    onAddClicked();
    event->accept();
    return;
  }
  QDialog::keyPressEvent(event);
}

void AddShowDialog::showContextMenu(const QPoint &pos) {
  auto *item = m_picker->resultList()->itemAt(pos);
  if (!item) {
    return;
  }
  const QString imdbId = item->data(Qt::UserRole).toString();
  if (imdbId.isEmpty()) {
    return;
  }

  const QString externalUrl = MediaItem::providerUrlForId(imdbId);

  CommonUi::ContextMenu::ContextMenuBuilder menu(this);
  menu.addCopyText(externalUrl.isEmpty() ? imdbId : externalUrl, QStringLiteral("Copy identifier"));
  menu.addOpenInBrowser(externalUrl);
  menu.exec(m_picker->resultList()->viewport()->mapToGlobal(pos));
}

bool AddShowDialog::eventFilter(QObject *obj, QEvent *event) {
  if (obj == m_picker->resultList() && event->type() == QEvent::MouseButtonRelease) {
    auto *me = static_cast<QMouseEvent *>(event);
    if (me->button() == Qt::LeftButton) {
      auto *item = m_picker->resultList()->itemAt(me->pos());
      if (item) {
        const QRect itemRect = m_picker->resultList()->visualItemRect(item);
        const QRect iconRect(itemRect.left(), itemRect.top(), 54, itemRect.height());
        if (iconRect.contains(me->pos())) {
          const QString imdbId = item->data(Qt::UserRole).toString();
          QPixmap pm = m_catalogue ? m_catalogue->cachedPoster(imdbId) : QPixmap();
          if (!pm.isNull()) {
            CommonUi::PreviewDialog::showPreview(pm, m_catalogue->cacheFilePath(imdbId), this);
            return true;
          }
        }
      }
    }
  }

  return QDialog::eventFilter(obj, event);
}
