#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

#include <optional>

// Dialog for linking Spotify artist identities.

class QWidget;

struct SpotifyArtistLink {
  QString spotifyId;
  QString name;
  QString url;
  QString imageUrl;
};

/// Searches Spotify's public artist catalogue and returns the chosen profile.
/// When `songTitle` is set, artists credited on a matching track are brought to
/// the top of the results and labelled with the local song.
std::optional<SpotifyArtistLink> selectSpotifyArtist(const QString &artistName,
                                                     const QString &songTitle,
                                                     QWidget *parent = nullptr);
/// Recognizes a pasted Spotify artist profile URL. The returned link keeps that
/// profile and names it "Unknown artist", so the picker can offer it without a
/// search hit.
std::optional<SpotifyArtistLink> spotifyArtistLinkFromUrl(const QString &text);
QList<SpotifyArtistLink> parseOmkarArtistResults(const QByteArray &payload);
