#pragma once

#include <QJsonObject>
#include <QMap>
#include <QPair>
#include <QString>
#include <QVector>

// Sound mappings, profiles and configuration storage.

struct SoundMapping {
    QString filePath;
    int volume = 80;
    QString alias;
    int order = 999;

    bool operator==(const SoundMapping &) const = default;
};

struct Profile {
    QMap<QString, SoundMapping> mappings;
    QString toggleMidiKey;
    QString destinationMidiKey;

    bool operator==(const Profile &) const = default;
};

struct AppConfig {
    QString selectedPort;
    QString selectedKeyboard = QStringLiteral("arturia_minilab");
    QString activeProfile = QStringLiteral("Default");
    QMap<QString, Profile> profiles{{QStringLiteral("Default"), Profile{}}};
    QByteArray windowGeometry;
    bool geometryStoredLocally = false;
    QString lastDirectory;
    bool singleInstance = true;
    QString destinationSink = QStringLiteral("GAME_SB_VOICE_DISCORD");
    QString singleInstanceKey;
    QString destinationKey;
    QString profileKey;
};

using AudioLink = QPair<QString, QString>;

QString midiToNoteName(int midiNumber);
QVector<AudioLink> allManagedLinks();
QVector<AudioLink> requiredLinks(const QString &mode);
QVector<AudioLink> parseActiveLinks(const QString &output);
bool mappingLessThan(const QPair<QString, SoundMapping> &left,
                     const QPair<QString, SoundMapping> &right);

class ConfigStore {
public:
    static constexpr int kDataRevision = 1;
    static QString defaultPath();
    static bool migrate(QJsonObject &data);
    static AppConfig fromJson(QJsonObject data);
    static QJsonObject toJson(const AppConfig &config);
    static bool load(const QString &path, AppConfig &config, QString *error = nullptr);
    static bool save(const QString &path, const AppConfig &config, QString *error = nullptr);
};

class GeometryStore {
public:
    static constexpr int kDataRevision = 1;
    static QString defaultPath();
    static bool load(const QString &path, const QByteArray &legacyGeometry,
                     QByteArray &geometry, bool *storedLocally = nullptr,
                     QString *error = nullptr);
    static bool save(const QString &path, const QByteArray &geometry,
                     QString *error = nullptr);
};