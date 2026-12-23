#pragma once

#include <QNetworkRequest>
#include <QUrl>

// Internal request and parsing helpers for Spotify cover search.

inline constexpr char kUserAgent[] =
    "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) "
    "Chrome/131.0.0.0 Safari/537.36";
inline constexpr char kFallbackArtistOverviewHash[] =
    "eafb1620d783ece118e72fbfede2b0064483e029d3c1aafafa1c2de0e25a89e7";

QNetworkRequest makeRequest(const QUrl &url);
