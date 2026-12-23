#pragma once

#include <QDialog>
#include <QString>
#include <QStringList>

class QLineEdit;
class QListWidget;

/// Chooses the library artist that another artist name should be treated as.
/// The list is built from the library's artist tags (hidden folders included,
/// ignored folders excluded), so a Spotify profile is not required.
class ArtistAliasDialog : public QDialog {
  Q_OBJECT

public:
  explicit ArtistAliasDialog(const QString &aliasArtist, const QStringList &knownArtists,
                             const QString &currentAlias = {}, QWidget *parent = nullptr);

  QString selectedAliasArtist() const;
  bool removeAliasRequested() const { return m_removeRequested; }

private:
  void applyFilter(const QString &text);
  void saveSelection();

  QString m_aliasArtist;
  QStringList m_knownArtists;
  QLineEdit *m_filterEdit = nullptr;
  QListWidget *m_artistList = nullptr;
  bool m_removeRequested = false;
};
