#include "soundboard_core.hpp"

#include <common-qt/json_store.h>
#include <common-qt/prelude.h>

namespace {
const QString kEasyEffectsSink = QStringLiteral("easyeffects_sink");
const QString kEasyEffectsSource = QStringLiteral("easyeffects_source");
const QString kSoundboardSink = QStringLiteral("Soundboard_Sink");
const QString kDiscordSink = QStringLiteral("Virtual_Mic_Sink");
const QString kGameSink = QStringLiteral("Game_Voice_Mic_Sink");

AudioLink link(const QString &sourceNode, const QString &sourcePort,
               const QString &destinationNode, const QString &destinationPort)
{
    return {sourceNode + QLatin1Char(':') + sourcePort,
            destinationNode + QLatin1Char(':') + destinationPort};
}

QJsonObject mappingToJson(const SoundMapping &mapping)
{
    return {{QStringLiteral("file_path"), mapping.filePath},
            {QStringLiteral("volume"), mapping.volume},
            {QStringLiteral("alias"), mapping.alias},
            {QStringLiteral("order"), mapping.order}};
}

SoundMapping mappingFromJson(const QJsonValue &value, int fallbackOrder)
{
    if (value.isString())
        return {value.toString(), 80, {}, fallbackOrder};

    const QJsonObject object = value.toObject();
    return {object.value(QStringLiteral("file_path")).toString(),
            object.value(QStringLiteral("volume")).toInt(80),
            object.value(QStringLiteral("alias")).toString(),
            object.value(QStringLiteral("order")).toInt(fallbackOrder)};
}

Profile profileFromJson(const QJsonObject &object)
{
    Profile profile;
    const QJsonObject mappings = object.value(QStringLiteral("mappings")).toObject();
    int fallbackOrder = 0;
    for (auto it = mappings.begin(); it != mappings.end(); ++it)
        profile.mappings.insert(it.key(), mappingFromJson(it.value(), fallbackOrder++));
    profile.toggleMidiKey = object.value(QStringLiteral("toggle_midi_key")).toString();
    profile.destinationMidiKey = object.value(QStringLiteral("destination_midi_key")).toString();
    return profile;
}

QJsonObject profileToJson(const Profile &profile)
{
    QJsonObject mappings;
    for (auto it = profile.mappings.cbegin(); it != profile.mappings.cend(); ++it)
        mappings.insert(it.key(), mappingToJson(it.value()));
    return {{QStringLiteral("mappings"), mappings},
            {QStringLiteral("toggle_midi_key"),
             profile.toggleMidiKey.isEmpty() ? QJsonValue(QJsonValue::Null)
                                             : QJsonValue(profile.toggleMidiKey)},
            {QStringLiteral("destination_midi_key"),
             profile.destinationMidiKey.isEmpty() ? QJsonValue(QJsonValue::Null)
                                                  : QJsonValue(profile.destinationMidiKey)}};
}

QVector<AudioLink> stereoLinks(const QString &sourceNode, const QString &sourcePrefix,
                               const QString &destinationNode,
                               const QString &destinationPrefix)
{
    return {link(sourceNode, sourcePrefix + QStringLiteral("_FL"), destinationNode,
                 destinationPrefix + QStringLiteral("_FL")),
            link(sourceNode, sourcePrefix + QStringLiteral("_FR"), destinationNode,
                 destinationPrefix + QStringLiteral("_FR"))};
}

void appendLinks(QVector<AudioLink> &target, const QVector<AudioLink> &links)
{
    target.reserve(target.size() + links.size());
    for (const auto &item : links)
        target.append(item);
}

QPair<int, int> mappingChannelAndValue(const QString &key)
{
    const QStringList parts = key.split(QLatin1Char('_'));
    if (key.startsWith(QStringLiteral("CC_")) && parts.size() == 3)
        return {parts.at(1).toInt(), parts.at(2).toInt()};
    if (parts.size() == 2)
        return {parts.at(0).toInt(), parts.at(1).toInt()};
    return {0, 0};
}
} // namespace

QString midiToNoteName(int midiNumber)
{
    static const QStringList notes{QStringLiteral("C"),  QStringLiteral("C#"),
                                   QStringLiteral("D"),  QStringLiteral("D#"),
                                   QStringLiteral("E"),  QStringLiteral("F"),
                                   QStringLiteral("F#"), QStringLiteral("G"),
                                   QStringLiteral("G#"), QStringLiteral("A"),
                                   QStringLiteral("A#"), QStringLiteral("B")};
    const int octave = midiNumber / 12 - 1;
    return QStringLiteral("%1%2 (Note %3)")
        .arg(notes.at(midiNumber % 12))
        .arg(octave)
        .arg(midiNumber);
}

QVector<AudioLink> allManagedLinks()
{
    QVector<AudioLink> links;
    appendLinks(links, stereoLinks(kEasyEffectsSource, QStringLiteral("capture"),
                                   kDiscordSink, QStringLiteral("playback")));
    appendLinks(links, stereoLinks(kEasyEffectsSource, QStringLiteral("capture"),
                                   kGameSink, QStringLiteral("playback")));
    appendLinks(links, stereoLinks(kSoundboardSink, QStringLiteral("monitor"),
                                   kDiscordSink, QStringLiteral("playback")));
    appendLinks(links, stereoLinks(kSoundboardSink, QStringLiteral("monitor"),
                                   kGameSink, QStringLiteral("playback")));
    appendLinks(links, stereoLinks(kSoundboardSink, QStringLiteral("monitor"),
                                   kEasyEffectsSink, QStringLiteral("playback")));
    return links;
}

QVector<AudioLink> requiredLinks(const QString &mode)
{
    QVector<AudioLink> links = stereoLinks(kSoundboardSink, QStringLiteral("monitor"),
                                            kEasyEffectsSink, QStringLiteral("playback"));
    const bool soundboardDiscord = mode == QStringLiteral("GAME_SB_VOICE_DISCORD")
                                   || mode == QStringLiteral("DISCORD_ONLY")
                                   || mode == QStringLiteral("BOTH_FULL");
    const bool voiceDiscord = soundboardDiscord
                              || mode == QStringLiteral("GAME_SB_ONLY_VOICE_DISCORD");
    const bool soundboardGame = mode == QStringLiteral("GAME_SB_VOICE_DISCORD")
                                || mode == QStringLiteral("GAME_SB_ONLY_VOICE_DISCORD")
                                || mode == QStringLiteral("GAME_ONLY")
                                || mode == QStringLiteral("BOTH_FULL")
                                || mode == QStringLiteral("GAME_SOUNDBOARD_ONLY");
    const bool voiceGame = mode == QStringLiteral("GAME_ONLY")
                           || mode == QStringLiteral("BOTH_FULL");
    if (soundboardDiscord)
        appendLinks(links, stereoLinks(kSoundboardSink, QStringLiteral("monitor"),
                                       kDiscordSink, QStringLiteral("playback")));
    if (voiceDiscord)
        appendLinks(links, stereoLinks(kEasyEffectsSource, QStringLiteral("capture"),
                                       kDiscordSink, QStringLiteral("playback")));
    if (soundboardGame)
        appendLinks(links, stereoLinks(kSoundboardSink, QStringLiteral("monitor"),
                                       kGameSink, QStringLiteral("playback")));
    if (voiceGame)
        appendLinks(links, stereoLinks(kEasyEffectsSource, QStringLiteral("capture"),
                                       kGameSink, QStringLiteral("playback")));
    return links;
}

QVector<AudioLink> parseActiveLinks(const QString &output)
{
    QVector<AudioLink> active;
    QString currentPort;
    for (const QString &line : output.split(QLatin1Char('\n'))) {
        const QString trimmed = line.trimmed();
        if (trimmed.isEmpty())
            continue;
        if (!trimmed.startsWith(QLatin1Char('|'))) {
            currentPort = trimmed;
        } else if (trimmed.startsWith(QStringLiteral("|->")) && !currentPort.isEmpty()) {
            active.append({currentPort, trimmed.sliced(3).trimmed()});
        } else if (trimmed.startsWith(QStringLiteral("|<-")) && !currentPort.isEmpty()) {
            active.append({trimmed.sliced(3).trimmed(), currentPort});
        }
    }
    return active;
}

bool mappingLessThan(const QPair<QString, SoundMapping> &left,
                     const QPair<QString, SoundMapping> &right)
{
    if (left.second.order != right.second.order)
        return left.second.order < right.second.order;
    return mappingChannelAndValue(left.first) < mappingChannelAndValue(right.first);
}

namespace {
// The config file lives in the synced dotfiles, so machine-specific entries
// (window geometry) are keyed by host name.
QString currentHostName()
{
    QString raw = QSysInfo::machineHostName().trimmed();
    if (raw.isEmpty())
        raw = qEnvironmentVariable("HOSTNAME").trimmed();
    if (raw.isEmpty())
        return QStringLiteral("unknown-host");

    QString sanitized;
    sanitized.reserve(raw.size());
    for (const QChar character : raw) {
        const bool safe = character.isLetterOrNumber() || character == '-'
                          || character == '_' || character == '.';
        sanitized.append(safe ? character : QLatin1Char('_'));
    }
    return sanitized;
}

QByteArray geometryForHost(const QJsonValue &stored, const QString &host)
{
    // Older configs kept a single geometry string instead of a per-host map.
    if (!stored.isObject())
        return QByteArray::fromBase64(stored.toString().toLatin1());
    return QByteArray::fromBase64(
        stored.toObject().value(host).toString().toLatin1());
}
} // namespace

QString ConfigStore::defaultPath()
{
    return QDir::homePath() + QStringLiteral("/.config/midi_soundboard.json");
}

bool ConfigStore::migrate(QJsonObject &data)
{
    static const QMap<QString, QString> legacyDestinations{
        {QStringLiteral("Virtual_Mic_Sink"), QStringLiteral("DISCORD_ONLY")},
        {QStringLiteral("Game_Voice_Mic_Sink"), QStringLiteral("GAME_ONLY")},
        {QStringLiteral("BOTH"), QStringLiteral("BOTH_FULL")},
        {QStringLiteral("GAME_SOUNDBOARD_ONLY"),
         QStringLiteral("GAME_SOUNDBOARD_ONLY")}};
    bool changed = false;
    const QString oldDestination = data.value(QStringLiteral("destination_sink")).toString();
    if (legacyDestinations.contains(oldDestination)) {
        data.insert(QStringLiteral("destination_sink"), legacyDestinations.value(oldDestination));
        changed = true;
    }

    if (!data.contains(QStringLiteral("profiles"))) {
        QJsonObject migratedMappings;
        const QJsonObject mappings = data.value(QStringLiteral("mappings")).toObject();
        int order = 0;
        for (auto it = mappings.begin(); it != mappings.end(); ++it) {
            const QString key = it.key().contains(QLatin1Char('_'))
                                    ? it.key()
                                    : QStringLiteral("0_") + it.key();
            migratedMappings.insert(key, mappingToJson(mappingFromJson(it.value(), order++)));
        }
        QJsonObject profile{{QStringLiteral("mappings"), migratedMappings},
                            {QStringLiteral("toggle_midi_key"),
                             data.value(QStringLiteral("toggle_midi_key"))},
                            {QStringLiteral("destination_midi_key"),
                             data.value(QStringLiteral("destination_midi_key"))}};
        data.insert(QStringLiteral("profiles"),
                    QJsonObject{{QStringLiteral("Default"), profile}});
        data.insert(QStringLiteral("active_profile"), QStringLiteral("Default"));
        changed = true;
    }
    return changed;
}

AppConfig ConfigStore::fromJson(QJsonObject data)
{
    migrate(data);
    AppConfig config;
    config.selectedPort = data.value(QStringLiteral("selected_port")).toString();
    config.selectedKeyboard = data.value(QStringLiteral("selected_keyboard"))
                                  .toString(QStringLiteral("arturia_minilab"));
    config.activeProfile = data.value(QStringLiteral("active_profile"))
                               .toString(QStringLiteral("Default"));
    config.windowGeometry =
        geometryForHost(data.value(QStringLiteral("window_geometry")),
                        currentHostName());
    config.lastDirectory = data.value(QStringLiteral("last_dir"))
                               .toString(QDir::homePath());
    config.singleInstance = data.value(QStringLiteral("single_instance")).toBool(true);
    config.destinationSink = data.value(QStringLiteral("destination_sink"))
                                 .toString(QStringLiteral("GAME_SB_VOICE_DISCORD"));
    config.singleInstanceKey = data.value(QStringLiteral("single_instance_key")).toString();
    config.destinationKey = data.value(QStringLiteral("destination_key")).toString();
    config.profileKey = data.value(QStringLiteral("profile_key")).toString();

    config.profiles.clear();
    const QJsonObject profiles = data.value(QStringLiteral("profiles")).toObject();
    for (auto it = profiles.begin(); it != profiles.end(); ++it)
        config.profiles.insert(it.key(), profileFromJson(it.value().toObject()));
    if (config.profiles.isEmpty())
        config.profiles.insert(QStringLiteral("Default"), Profile{});
    if (!config.profiles.contains(config.activeProfile))
        config.activeProfile = config.profiles.firstKey();
    return config;
}

QJsonObject ConfigStore::toJson(const AppConfig &config)
{
    QJsonObject profiles;
    for (auto it = config.profiles.cbegin(); it != config.profiles.cend(); ++it)
        profiles.insert(it.key(), profileToJson(it.value()));
    return {{QStringLiteral("selected_port"), config.selectedPort},
            {QStringLiteral("selected_keyboard"), config.selectedKeyboard},
            {QStringLiteral("active_profile"), config.activeProfile},
            {QStringLiteral("profiles"), profiles},
            {QStringLiteral("window_geometry"),
             QJsonObject{{currentHostName(),
                          QString::fromLatin1(config.windowGeometry.toBase64())}}},
            {QStringLiteral("last_dir"), config.lastDirectory},
            {QStringLiteral("single_instance"), config.singleInstance},
            {QStringLiteral("destination_sink"), config.destinationSink},
            {QStringLiteral("single_instance_key"), config.singleInstanceKey},
            {QStringLiteral("destination_key"), config.destinationKey},
            {QStringLiteral("profile_key"), config.profileKey}};
}

bool ConfigStore::load(const QString &path, AppConfig &config, QString *error)
{
    QString source = path;
    if (!QFileInfo::exists(source) && QFileInfo::exists(path + QStringLiteral(".bak")))
        source += QStringLiteral(".bak");
    QString message;
    QJsonObject data = CommonUi::JsonStore::readObject(source, &message);
    if (!message.isEmpty()) {
        const QString backup = path + QStringLiteral(".bak");
        if (source == path && QFileInfo::exists(backup)) {
            data = CommonUi::JsonStore::readObject(backup, &message);
            if (message.isEmpty())
                source = backup;
        }
        if (!message.isEmpty()) {
            if (error)
                *error = message;
            return false;
        }
    }
    const bool migrated = migrate(data);
    config = fromJson(data);
    if (migrated && !save(path, config, error))
        return false;
    return true;
}

bool ConfigStore::save(const QString &path, const AppConfig &config, QString *error)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QJsonObject previous;
    if (QFileInfo::exists(path)) {
        QFile current(path);
        if (current.open(QIODevice::ReadOnly)) {
            QJsonParseError parseError;
            const QJsonDocument document = QJsonDocument::fromJson(current.readAll(), &parseError);
            if (parseError.error == QJsonParseError::NoError && document.isObject()) {
                previous = document.object();
                QFile::remove(path + QStringLiteral(".bak"));
                QFile::copy(path, path + QStringLiteral(".bak"));
            }
        }
    }

    // Overlay, don't replace: the file is synced, so an older build must not
    // drop keys it does not know.
    QJsonObject object = previous;
    const QJsonObject mapped = toJson(config);
    for (auto it = mapped.constBegin(); it != mapped.constEnd(); ++it) {
        object.insert(it.key(), it.value());
    }
    // Keep the geometry the other machines sharing this config recorded.
    const QJsonValue previousGeometry =
        previous.value(QStringLiteral("window_geometry"));
    if (previousGeometry.isObject()) {
        QJsonObject geometry = previousGeometry.toObject();
        geometry.insert(currentHostName(),
                        object.value(QStringLiteral("window_geometry"))
                            .toObject()
                            .value(currentHostName()));
        object.insert(QStringLiteral("window_geometry"), geometry);
    }

    return CommonUi::JsonStore::write(path, object, error);
}
