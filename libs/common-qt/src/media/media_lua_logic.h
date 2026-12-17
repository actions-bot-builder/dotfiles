#pragma once

#include <common-qt/media_cli_utils.h>
#include <common-qt/media_filename_parser.h>

#include <QStringList>

#include <optional>

namespace CommonUi::MediaLuaLogic {

SeasonEpisode parseSeasonEpisode(const QString &fileName, const QStringList &parentFolders);
QString showTitlePrefix(const QString &baseName);
bool isMediaFile(const QString &fileName);
std::optional<int> releaseEpisodeNumber(const QString &fileName);
QString findNextEpisode(const QString &currentPath, const QStringList &parentFolders,
                        const QStringList &candidates);

bool isCreditsChapterTitle(const QString &title);
bool isInsideCreditsChapter(const QList<MediaChapter> &chapters, double positionSeconds);
bool isInsideShortFinalChapter(const QList<MediaChapter> &chapters, double positionSeconds);

}
