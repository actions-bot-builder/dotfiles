#include "tageditor_dialog.h"
#include "config.h"
#include <common-qt/ui.h>

#include "../metadata/tag_reader.h"
#include <common-qt/file_mtime_guard.h>
#include <common-qt/inline_completer.h>
#include <common-qt/theme.h>
#include <common-qt/widgets.h>

#include <QHBoxLayout>
#include <QEvent>
#include <QLabel>
#include <QPalette>
#include <QRegularExpression>
#include <QSet>
#include <QVector>

namespace {

int editDistance(const QString &left, const QString &right) {
  QVector<int> previous(right.size() + 1);
  QVector<int> current(right.size() + 1);
  for (int column = 0; column <= right.size(); ++column) {
    previous[column] = column;
  }

  for (int row = 1; row <= left.size(); ++row) {
    current[0] = row;
    for (int column = 1; column <= right.size(); ++column) {
      const int substitution =
          previous[column - 1] + (left.at(row - 1) == right.at(column - 1) ? 0 : 1);
      current[column] = qMin(qMin(previous[column] + 1, current[column - 1] + 1), substitution);
    }
    previous.swap(current);
  }
  return previous.at(right.size());
}

/// Completes only the artist after the last `;`, so the field can hold a list
/// like "The Beatles; The Beach Boys" while each name is typed.
CommonUi::InlineCompleter::Suggestion suggestArtistAfterSeparator(
    const QString &text, const QStringList &knownArtists) {
  int tokenStart = text.lastIndexOf(QLatin1Char(';')) + 1;
  while (tokenStart < text.size() && text.at(tokenStart).isSpace()) {
    ++tokenStart;
  }
  const QString prefix = text.mid(tokenStart);
  if (prefix.isEmpty()) {
    return {};
  }
  const CommonUi::InlineCompleter::Suggestion match =
      CommonUi::InlineCompleter::matchPrefixList(prefix, knownArtists, Qt::CaseInsensitive);
  if (!match.isValid()) {
    return {};
  }
  return {text.left(tokenStart) + match.fullText, match.suffix};
}

QString similarArtistName(const QString &artist, const QStringList &knownArtists) {
  const QString normalizedArtist = artist.trimmed().toCaseFolded();
  if (normalizedArtist.size() < 4) {
    return {};
  }

  for (const QString &candidate : knownArtists) {
    if (candidate.trimmed().toCaseFolded() == normalizedArtist) {
      return {};
    }
  }

  const int maxDistance = qBound(1, (normalizedArtist.size() + 1) / 3, 3);
  QString bestMatch;
  int bestDistance = maxDistance + 1;
  for (const QString &candidate : knownArtists) {
    const QString normalizedCandidate = candidate.trimmed().toCaseFolded();
    if (normalizedCandidate.size() < 4 ||
        qAbs(normalizedCandidate.size() - normalizedArtist.size()) > maxDistance) {
      continue;
    }

    const int distance = editDistance(normalizedArtist, normalizedCandidate);
    if (distance < bestDistance ||
        (distance == bestDistance && candidate.compare(bestMatch, Qt::CaseInsensitive) < 0)) {
      bestDistance = distance;
      bestMatch = candidate;
    }
  }
  return bestDistance <= maxDistance ? bestMatch : QString();
}

} // namespace

TagEditorDialog::TagEditorDialog(const TrackItem &item, QWidget *parent)
    : TagEditorDialog(item, {}, parent) {}

TagEditorDialog::TagEditorDialog(const TrackItem &item, const QStringList &knownArtists,
                                 QWidget *parent)
    : QDialog(parent), m_item(item) {
  QSet<QString> seen;
  for (const QString &artist : knownArtists) {
    const QString name = artist.trimmed();
    const QString key = name.toCaseFolded();
    if (!key.isEmpty() && !seen.contains(key)) {
      seen.insert(key);
      m_knownArtists.append(name);
    }
  }
  m_knownArtists.sort(Qt::CaseInsensitive);
  setupUi();
  const QStringList artists = m_knownArtists;
  m_artistCompleter->setProvider([artists](const QString &text, int) {
    return suggestArtistAfterSeparator(text, artists);
  });
  updateSimilarArtistHint();
}

void TagEditorDialog::setupUi() {
  auto *root = CommonUi::initDialog(
      this, QStringLiteral("Edit Tags — %1").arg(m_item.displayTitle()), 460, 280);

  auto *pathLabel = new QLabel(m_item.filePath, this);
  CommonUi::setTextStyle(pathLabel, CommonUi::TextStyles::Caption);
  pathLabel->setWordWrap(true);
  root->addWidget(pathLabel);

  auto *form = new QFormLayout();
  form->setSpacing(8);

  m_titleEdit = new QLineEdit(m_item.title, this);
  form->addRow("Title:", m_titleEdit);

  auto *artistRow = new QWidget(this);
  auto *artistLayout = new QHBoxLayout(artistRow);
  artistLayout->setContentsMargins(0, 0, 0, 0);
  artistLayout->setSpacing(8);

  m_artistEdit = new QLineEdit(m_item.artist, artistRow);
  m_artistEdit->setObjectName(QStringLiteral("artistTagEdit"));
  m_artistCompleter = new CommonUi::InlineCompleter(m_artistEdit);
  m_artistCompleter->setObjectName(QStringLiteral("artistTagCompleter"));
  m_artistCompleter->attachTo(m_artistEdit);
  artistLayout->addWidget(m_artistEdit, 1);

  m_similarArtistHint = new QLabel(artistRow);
  m_similarArtistHint->setObjectName(QStringLiteral("similarArtistHint"));
  CommonUi::setTextStyle(m_similarArtistHint,
                         {CommonUi::ColorRole::Orange, CommonUi::FontScale::Xs});
  m_similarArtistHint->setCursor(Qt::PointingHandCursor);
  m_similarArtistHint->setToolTip(QStringLiteral("Click to replace with this artist"));
  m_similarArtistHint->installEventFilter(this);
  m_similarArtistHint->hide();
  artistLayout->addWidget(m_similarArtistHint);
  form->addRow("Artist:", artistRow);

  connect(m_artistEdit, &QLineEdit::textChanged, this,
          [this]() { updateSimilarArtistHint(); });

  m_albumEdit = new QLineEdit(m_item.album, this);
  form->addRow("Album:", m_albumEdit);

  m_genreEdit = new QLineEdit(m_item.genre, this);
  form->addRow("Genre:", m_genreEdit);

  m_yearSpin = new QSpinBox(this);
  m_yearSpin->setRange(0, 9999);
  m_yearSpin->setValue(m_item.year);
  form->addRow("Year:", m_yearSpin);

  m_trackSpin = new QSpinBox(this);
  m_trackSpin->setRange(0, 9999);
  m_trackSpin->setValue(m_item.trackNumber);
  form->addRow("Track #:", m_trackSpin);

  root->addLayout(form);

  auto *inferBtn = new QPushButton("Infer from Path", this);
  inferBtn->setObjectName(QStringLiteral("inferTagsFromPathButton"));
  inferBtn->setToolTip("Set the artist from the first '-' segment and the title from the last");
  connect(inferBtn, &QPushButton::clicked, this, &TagEditorDialog::onInferFromPathClicked);
  root->addWidget(inferBtn, 0, Qt::AlignLeft);

  auto *saveButton = CommonUi::addDialogButtons(root, this, QStringLiteral("Save"));
  connect(saveButton, &QPushButton::clicked, this, &TagEditorDialog::onSaveClicked);
}

namespace {

/// Splits a file name's artist part into credits. `ft` only separates when
/// it is a word of its own, so "Daft Punk" stays one name while "A ft B" does
/// not. Every surrounding space is dropped: the field stores "A;B".
QString normalizeArtistSeparators(const QString &artist) {
  static const QRegularExpression separators(
      QStringLiteral(R"(\s*[;，&]\s*|\s+ft\s+)"),
      QRegularExpression::CaseInsensitiveOption);
  QStringList names;
  const QStringList parts = artist.split(separators, Qt::SkipEmptyParts);
  for (const QString &part : parts) {
    const QString name = part.trimmed();
    if (!name.isEmpty()) {
      names.append(name);
    }
  }
  return names.join(QLatin1Char(';'));
}

} // namespace

void TagEditorDialog::onInferFromPathClicked() {
  m_similarArtistHint->hide();
  const QString stem = QFileInfo(m_item.filePath).completeBaseName();
  const int idx = stem.indexOf(QLatin1Char('-'));
  if (idx != -1) {
    QString artist = stem.left(idx).trimmed();
    const QString title = stem.mid(idx + 1).trimmed();
    if (!artist.isEmpty()) {
      artist = normalizeArtistSeparators(artist);
      m_artistEdit->setText(artist);
    }
    if (!title.isEmpty()) {
      m_titleEdit->setText(title);
    }
  } else {
    m_titleEdit->setText(stem.trimmed());
  }
  updateSimilarArtistHint();
}

void TagEditorDialog::updateSimilarArtistHint() {
  const QString similar = similarArtistName(m_artistEdit->text(), m_knownArtists);
  m_currentSimilarArtist = similar;
  if (similar.isEmpty()) {
    m_similarArtistHint->hide();
    return;
  }
  m_similarArtistHint->setText(QStringLiteral("Similar to: %1").arg(similar));
  m_similarArtistHint->show();
}

bool TagEditorDialog::eventFilter(QObject *watched, QEvent *event) {
  if (watched == m_similarArtistHint && event->type() == QEvent::MouseButtonRelease) {
    auto *me = static_cast<QMouseEvent *>(event);
    if (me->button() == Qt::LeftButton && !m_currentSimilarArtist.isEmpty()) {
      m_artistEdit->setText(m_currentSimilarArtist);
      m_artistEdit->setFocus();
      return true;
    }
  }
  return QDialog::eventFilter(watched, event);
}

void TagEditorDialog::onSaveClicked() {
  bool ok = false;
  {
    CommonUi::FileMtimeGuard mtimeGuard(m_item.filePath);
    ok = TagReader::writeMetadata(
        m_item.filePath, m_titleEdit->text().trimmed(), m_artistEdit->text().trimmed(),
        m_albumEdit->text().trimmed(), m_genreEdit->text().trimmed(), m_yearSpin->value(),
        m_trackSpin->value());
  }

  if (!ok) {
    CommonUi::showWarning(this, "Error", "Failed to save tags to audio file.");
    return;
  }

  m_item.title = m_titleEdit->text().trimmed();
  m_item.artist = m_artistEdit->text().trimmed();
  m_item.album = m_albumEdit->text().trimmed();
  m_item.genre = m_genreEdit->text().trimmed();
  m_item.year = m_yearSpin->value();
  m_item.trackNumber = m_trackSpin->value();
  accept();
}

TrackItem TagEditorDialog::updatedTrackItem() const {
  return m_item;
}
