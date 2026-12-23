#include "media_command.h"
#include <common-qt/prelude.h>


namespace {

QRegularExpression timePattern()
{
    static const QRegularExpression pattern(QStringLiteral(R"(^\s*(?:(\d+):)?(\d{1,2}):(\d{2})\s*$)"));
    return pattern;
}

} // namespace

int parseTimeToSeconds(const QString &text)
{
    const QRegularExpressionMatch match = timePattern().match(text);
    if (!match.hasMatch()) {
        return -1;
    }

    const int hours = match.captured(1).isEmpty() ? 0 : match.captured(1).toInt();
    const int minutes = match.captured(2).toInt();
    const int seconds = match.captured(3).toInt();
    return hours * 3600 + minutes * 60 + seconds;
}

double progressFromTimeString(const QString &text)
{
    const int separator = text.indexOf(QLatin1Char('/'));
    if (separator < 0) {
        return -1.0;
    }

    const int current = parseTimeToSeconds(text.left(separator));
    const int total = parseTimeToSeconds(text.mid(separator + 1));
    if (current < 0 || total <= 0) {
        return -1.0;
    }

    return qBound(0.0, static_cast<double>(current) / static_cast<double>(total), 1.0);
}

MediaCommand parseMediaCommand(const QString &line)
{
    const QStringList parts = line.split(QLatin1Char('|'));
    const QString command = parts.value(0);

    MediaCommand parsed;
    if (command == QLatin1String("SONG") && parts.size() >= 3) {
        parsed.type = MediaCommand::Type::Song;
        parsed.title = parts.at(1);
        parsed.artist = parts.at(2);
        if (parts.size() > 3) {
            parsed.artUrl = parts.at(3).trimmed();
        }
        return parsed;
    }

    if (command == QLatin1String("SEEK") && parts.size() >= 2) {
        parsed.type = MediaCommand::Type::Seek;
        parsed.timeText = parts.at(1);
        if (parts.size() > 2 && !parts.at(2).trimmed().isEmpty()) {
            parsed.title = parts.at(2);
        }
        if (parts.size() > 3 && !parts.at(3).trimmed().isEmpty()) {
            parsed.artist = parts.at(3);
        }

        bool hasExplicitProgress = false;
        if (parts.size() > 5) {
            const double position = parts.at(4).toDouble(&hasExplicitProgress);
            bool durationOk = false;
            const double duration = parts.at(5).toDouble(&durationOk);
            if (hasExplicitProgress && durationOk && duration > 0.0) {
                parsed.hasProgress = true;
                parsed.progress = qBound(0.0, position / duration, 1.0);
            }
        }

        if (!parsed.hasProgress) {
            const double fromText = progressFromTimeString(parsed.timeText);
            if (fromText >= 0.0) {
                parsed.hasProgress = true;
                parsed.progress = fromText;
            }
        }

        // smart_player.sh leaves the explicit position/duration fields empty and puts
        // the artwork after them, so both message shapes stay unambiguous.
        if (parts.size() > 6) {
            parsed.artUrl = parts.at(6).trimmed();
        }
        return parsed;
    }

    return parsed;
}
