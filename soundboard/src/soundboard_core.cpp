#include "soundboard_core.hpp"

#include <common-qt/json_store.h>
#include <common-qt/prelude.h>

namespace {
const QString kGeometryAppName = QStringLiteral("midi_soundboard");
const QString kGeometryFileName = QStringLiteral("geometry.json");
const QString kLegacyGeometryKey = QStringLiteral("window_geometry");
const QString kGeometryKey = QStringLiteral("geometry");
const QString kDataRevisionKey =
    QString::fromLatin1(CommonUi::JsonStore::kDataRevisionKey);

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

QJsonObject mergeProfileUnknownFields(const QJsonObject &previous,
                                     const QJsonObject &mapped)
{
    QJsonObject merged = previous;
    for (auto it = mapped.constBegin(); it != mapped.constEnd(); ++it) {
        if (it.key() != QStringLiteral("mappings"))
            merged.insert(it.key(), it.value());
    }

    QJsonObject mappings;
    const QJsonObject previousMappings =
        previous.value(QStringLiteral("mappings")).toObject();
    const QJsonObject mappedMappings =
        mapped.value(QStringLiteral("mappings")).toObject();
    for (auto it = mappedMappings.constBegin(); it != mappedMappings.constEnd(); ++it) {
        QJsonObject mapping = previousMappings.value(it.key()).toObject();
        const QJsonObject knownFields = it.value().toObject();
        for (auto field = knownFields.constBegin(); field != knownFields.constEnd(); ++field)
            mapping.insert(field.key(), field.value());
        mappings.insert(it.key(), mapping);
    }
    merged.insert(QStringLiteral("mappings"), mappings);
    return merged;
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
QString currentHostName()
{
    return CommonUi::JsonStore::hostName();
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
            {QStringLiteral("last_dir"), config.lastDirectory},
            {QStringLiteral("single_instance"), config.singleInstance},
            {QStringLiteral("destination_sink"), config.destinationSink},
            {QStringLiteral("single_instance_key"), config.singleInstanceKey},
            {QStringLiteral("destination_key"), config.destinationKey},
            {QStringLiteral("profile_key"), config.profileKey},
            {kDataRevisionKey, kDataRevision}};
}

bool ConfigStore::load(const QString &path, AppConfig &config, QString *error)
{
    if (error)
        error->clear();
    QString source = path;
    if (!QFileInfo::exists(source) && QFileInfo::exists(path + QStringLiteral(".bak")))
        source += QStringLiteral(".bak");
    if (!QFileInfo::exists(source)) {
        config = AppConfig{};
        config.lastDirectory = QDir::homePath();
        return true;
    }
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
    if (migrated && CommonUi::JsonStore::dataRevision(data) > kDataRevision) {
        if (error) {
            *error = QStringLiteral(
                "Config was written by a newer app version; migration was not saved");
        }
    } else if (migrated) {
        QString saveError;
        if (!save(path, config, &saveError) && error)
            *error = saveError;
    }
    return true;
}

bool ConfigStore::save(const QString &path, const AppConfig &config, QString *error)
{
    if (error)
        error->clear();

    if (QFileInfo::exists(path)) {
        QString readError;
        const QJsonObject previous = CommonUi::JsonStore::readObject(path, &readError);
        if (!readError.isEmpty()) {
            if (error)
                *error = readError;
            return false;
        }
        if (CommonUi::JsonStore::dataRevision(previous) > kDataRevision) {
            if (error)
                *error = QStringLiteral("Config was written by a newer app version");
            return false;
        }
        QFile::remove(path + QStringLiteral(".bak"));
        QFile::copy(path, path + QStringLiteral(".bak"));
    }

    const QJsonObject mapped = toJson(config);
    const bool saved = CommonUi::JsonStore::updateIf(
        path, [&config, &mapped, error](QJsonObject &object) {
            if (CommonUi::JsonStore::dataRevision(object) > kDataRevision) {
                if (error)
                    *error = QStringLiteral("Config was written by a newer app version");
                return false;
            }
            const QJsonObject previousProfiles =
                object.value(QStringLiteral("profiles")).toObject();
            QJsonObject profiles =
                mapped.value(QStringLiteral("profiles")).toObject();
            for (auto it = profiles.begin(); it != profiles.end(); ++it)
                it.value() = mergeProfileUnknownFields(
                    previousProfiles.value(it.key()).toObject(), it.value().toObject());
            for (auto it = mapped.constBegin(); it != mapped.constEnd(); ++it) {
                if (it.key() != QStringLiteral("profiles"))
                    object.insert(it.key(), it.value());
            }
            object.insert(QStringLiteral("profiles"), profiles);

            if (config.geometryStoredLocally) {
                const QJsonValue legacyGeometry = object.value(kLegacyGeometryKey);
                if (legacyGeometry.isObject()) {
                    QJsonObject perHostGeometry = legacyGeometry.toObject();
                    perHostGeometry.remove(currentHostName());
                    if (perHostGeometry.isEmpty())
                        object.remove(kLegacyGeometryKey);
                    else
                        object.insert(kLegacyGeometryKey, perHostGeometry);
                } else {
                    object.remove(kLegacyGeometryKey);
                }
            }
            return true;
        });
    if (!saved && error && error->isEmpty())
        *error = QStringLiteral("Could not save config to %1").arg(path);
    return saved;
}

QString GeometryStore::defaultPath()
{
    return CommonUi::JsonStore::dataPath(kGeometryAppName, kGeometryFileName);
}

bool GeometryStore::load(const QString &path, const QByteArray &legacyGeometry,
                         QByteArray &geometry, bool *storedLocally, QString *error)
{
    if (error)
        error->clear();
    if (storedLocally)
        *storedLocally = false;
    geometry = legacyGeometry;

    if (!QFileInfo::exists(path)) {
        if (legacyGeometry.isEmpty()) {
            if (storedLocally)
                *storedLocally = true;
            return true;
        }
        if (!save(path, legacyGeometry, error))
            return false;
        if (storedLocally)
            *storedLocally = true;
        return true;
    }

    QString readError;
    const QJsonObject data = CommonUi::JsonStore::readObject(path, &readError);
    if (!readError.isEmpty()) {
        if (error)
            *error = readError;
        return false;
    }
    const bool canWrite =
        CommonUi::JsonStore::dataRevision(data) <= kDataRevision;

    const QJsonValue storedGeometry = data.value(kGeometryKey);
    if (!storedGeometry.isUndefined() && !storedGeometry.isString()) {
        if (error)
            *error = QStringLiteral("Local geometry has an invalid format");
        return false;
    }
    if (storedGeometry.isString()) {
        const QByteArray decoded =
            QByteArray::fromBase64(storedGeometry.toString().toLatin1());
        if (!storedGeometry.toString().isEmpty() && decoded.isEmpty()) {
            if (error)
                *error = QStringLiteral("Local geometry is not valid base64 data");
            return false;
        }
        if (!decoded.isEmpty())
            geometry = decoded;
    }

    if (!canWrite) {
        if (error)
            *error = QStringLiteral(
                "Local geometry was written by a newer app version; it was not modified");
        return true;
    }

    if (CommonUi::JsonStore::dataRevision(data) < kDataRevision ||
        !storedGeometry.isString() || storedGeometry.toString().isEmpty()) {
        if (!geometry.isEmpty() && !save(path, geometry, error))
            return true;
    }
    if (storedLocally)
        *storedLocally = true;
    return true;
}

bool GeometryStore::save(const QString &path, const QByteArray &geometry,
                         QString *error)
{
    if (error)
        error->clear();
    if (geometry.isEmpty()) {
        if (error)
            *error = QStringLiteral("Cannot save empty window geometry");
        return false;
    }

    const QJsonObject mapped{
        {kGeometryKey, QString::fromLatin1(geometry.toBase64())}};
    if (CommonUi::JsonStore::saveShared(path, mapped, kDataRevision))
        return true;
    if (error)
        *error = QStringLiteral("Could not save local window geometry to %1").arg(path);
    return false;
}
