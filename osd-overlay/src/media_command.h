#pragma once

#include <QString>

/// One message from `smart_player.sh` on /tmp/ql_osd_pipe.
struct MediaCommand {
    enum class Type {
        None,
        Song,
        Seek,
    };

    Type type = Type::None;
    QString title;
    QString artist;
    QString timeText;
    bool hasProgress = false;
    double progress = 0.0;
    /// `mpris:artUrl` from the player: a local file, an `http(s)` URL, or a data URL.
    QString artUrl;
};

MediaCommand parseMediaCommand(const QString &line);

/// Parses `M:SS` or `H:MM:SS`; returns -1 when the text is not a timestamp.
int parseTimeToSeconds(const QString &text);

/// Parses `current / total`; returns a negative value when progress is unknown.
double progressFromTimeString(const QString &text);
