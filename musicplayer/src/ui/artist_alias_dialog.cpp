#include "artist_alias_dialog.h"
#include "config.h"

#include <common-qt/small_button.h>
#include <common-qt/theme.h>
#include <common-qt/ui.h>
#include <common-qt/widgets.h>

#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSet>
#include <QVBoxLayout>

ArtistAliasDialog::ArtistAliasDialog(const QString &aliasArtist, const QStringList &knownArtists,
                                     const QString &currentAlias, QWidget *parent)
    : QDialog(parent), m_aliasArtist(aliasArtist.trimmed()) {
  setObjectName(QStringLiteral("artistAliasDialog"));
  setWindowTitle(QStringLiteral("Alias for %1").arg(m_aliasArtist));

  auto *root = CommonUi::initDialog(
      this, QStringLiteral("Alias for — %1").arg(m_aliasArtist), 420, 380);

  auto *hint = new QLabel(
      QStringLiteral("Choose the library artist \"%1\" should also match when filtering. "
                     "File tags and Spotify links are not changed.")
          .arg(m_aliasArtist),
      this);
  CommonUi::setTextStyle(hint, CommonUi::TextStyles::Caption);
  hint->setWordWrap(true);
  root->addWidget(hint);

  auto *label = new QLabel(QStringLiteral("Library artists:"), this);
  root->addWidget(label);

  m_filterEdit = new QLineEdit(this);
  m_filterEdit->setObjectName(QStringLiteral("aliasArtistFilter"));
  m_filterEdit->setPlaceholderText(QStringLiteral("Filter library artists…"));
  root->addWidget(m_filterEdit);

  m_artistList = new QListWidget(this);
  m_artistList->setObjectName(QStringLiteral("aliasArtistList"));
  m_artistList->setFrameShape(QFrame::NoFrame);
  m_artistList->setUniformItemSizes(true);
  m_artistList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  CommonUi::makeFlat(m_artistList);
  root->addWidget(m_artistList, 1);

  QStringList candidates;
  QSet<QString> seen;
  const QString sourceKey = spotifyArtistKey(m_aliasArtist);
  const auto appendCandidate = [&candidates, &seen, sourceKey](const QString &artist) {
    const QString name = artist.trimmed();
    const QString key = spotifyArtistKey(name);
    if (key.isEmpty() || key == sourceKey || seen.contains(key)) {
      return;
    }
    seen.insert(key);
    candidates.append(name);
  };
  for (const QString &artist : knownArtists) {
    appendCandidate(artist);
  }
  appendCandidate(currentAlias);
  candidates.sort(Qt::CaseInsensitive);

  QListWidgetItem *currentItem = nullptr;
  const QString currentKey = spotifyArtistKey(currentAlias);
  for (const QString &artist : candidates) {
    auto *item = new QListWidgetItem(artist, m_artistList);
    item->setData(Qt::UserRole, artist);
    if (!currentKey.isEmpty() && spotifyArtistKey(artist) == currentKey) {
      currentItem = item;
    }
  }
  if (currentItem) {
    m_artistList->setCurrentItem(currentItem);
    m_artistList->scrollToItem(currentItem);
  }

  connect(m_filterEdit, &QLineEdit::textChanged, this, &ArtistAliasDialog::applyFilter);
  connect(m_artistList, &QListWidget::itemDoubleClicked, this,
          [this](QListWidgetItem *) { saveSelection(); });

  if (!currentAlias.trimmed().isEmpty()) {
    auto *removeButton = new CommonUi::SmallButton(QStringLiteral("Remove Alias"), this);
    removeButton->setObjectName(QStringLiteral("removeArtistAliasButton"));
    connect(removeButton, &QPushButton::clicked, this, [this]() {
      m_removeRequested = true;
      accept();
    });
    root->addWidget(removeButton, 0, Qt::AlignLeft);
  }

  auto *saveButton = CommonUi::addDialogButtons(root, this, QStringLiteral("Save"));
  saveButton->setObjectName(QStringLiteral("saveArtistAliasButton"));
  connect(saveButton, &QPushButton::clicked, this, [this]() { saveSelection(); });
}

QString ArtistAliasDialog::selectedAliasArtist() const {
  const QListWidgetItem *item = m_artistList->currentItem();
  if (!item || item->isHidden()) {
    return {};
  }
  return item->data(Qt::UserRole).toString();
}

void ArtistAliasDialog::applyFilter(const QString &text) {
  const QString needle = text.trimmed().toCaseFolded();
  for (int index = 0; index < m_artistList->count(); ++index) {
    QListWidgetItem *item = m_artistList->item(index);
    item->setHidden(!needle.isEmpty() && !item->text().toCaseFolded().contains(needle));
  }
}

void ArtistAliasDialog::saveSelection() {
  if (selectedAliasArtist().isEmpty()) {
    CommonUi::showWarning(this, QStringLiteral("Choose a library artist"),
                          QStringLiteral("Select the artist this name should alias."));
    return;
  }
  accept();
}
