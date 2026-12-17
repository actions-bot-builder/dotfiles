#include "mediamenuwindow.h"

#include <common-qt/async_video_frame_extractor.h>

#include <QFileInfo>
#include <QUrl>

#include <algorithm>
#include <cmath>

namespace {

constexpr qint64 kPlayingPreviewIntervalMs = 5000;
constexpr qint64 kPreviewTimeoutMs = 5000;
constexpr double kPreviewPositionTolerance = 0.2;

} // namespace

void MediaHubClient::refreshMpvPreviews() {
    for (auto it = m_mpvPreviews.begin(); it != m_mpvPreviews.end();) {
        const auto player = std::find_if(
            m_mprisPlayers.cbegin(), m_mprisPlayers.cend(), [&](const BrowserMediaPlayer &p) {
                return p.isMpv && p.id == it.key() && p.url == it->url;
            });
        if (player == m_mprisPlayers.cend()) {
            it->extractor->disconnect(this);
            it->extractor->cancel();
            it->extractor->deleteLater();
            it = m_mpvPreviews.erase(it);
        } else {
            ++it;
        }
    }

    for (const BrowserMediaPlayer &player : m_mprisPlayers) {
        if (!player.isMpv) {
            continue;
        }
        const QString path = QUrl(player.url).toLocalFile();
        if (path.isEmpty()) {
            continue;
        }

        auto it = m_mpvPreviews.find(player.id);
        if (it == m_mpvPreviews.end()) {
            const QFileInfo file(path);
            if (!file.isFile() || !file.isReadable()) {
                continue;
            }
            it = m_mpvPreviews.insert(player.id, MpvPreview{});
            it->url = player.url;
            it->extractor = new CommonUi::AsyncVideoFrameExtractor(this);
            connect(it->extractor, &CommonUi::AsyncVideoFrameExtractor::frameReady, this,
                    [this, id = player.id](const QString &, double, const QImage &image) {
                        MpvPreview &preview = *m_mpvPreviews.find(id);
                        preview.pending = false;
                        preview.failed = image.isNull();
                        if (!image.isNull()) {
                            preview.frame = QPixmap::fromImage(image);
                            emit stateUpdated();
                        }
                    });
        }

        if (it->pending && it->requestedAt.hasExpired(kPreviewTimeoutMs)) {
            it->extractor->cancel();
            it->pending = false;
            it->failed = true;
        }
        if (it->pending || it->failed) {
            continue;
        }
        if (it->requestedAt.isValid() &&
            (std::abs(player.position - it->position) < kPreviewPositionTolerance ||
             (player.playing && !it->requestedAt.hasExpired(kPlayingPreviewIntervalMs)))) {
            continue;
        }
        it->pending = true;
        it->position = player.position;
        it->requestedAt.start();
        it->extractor->extractFrame(path, player.position, 320);
    }
}
