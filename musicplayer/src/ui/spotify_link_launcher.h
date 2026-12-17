#pragma once

#include <QString>

namespace SpotifyLinkLauncher {

/// Opens a Spotify artist profile in the native client, an installed Spotify
/// web app, or the user's browser, in that order.
void openArtistUrl(const QString &url);

} // namespace SpotifyLinkLauncher
