#pragma once

#include "../audio/timeline_command.h"

#include <common-qt/session_journal.h>
#include <common-qt/audio_metadata.h>

#include <QList>
#include <QMetaObject>
#include <QObject>
#include <QString>

class TimelineDocument;

/// The editor's crash-recovery journal: a `CommonUi::SessionJournal` whose
/// state file is the project manifest, plus the counts the recovery dialog
/// shows. The journal is internal; user projects are `.mue` archives.
///
/// Every command rewrites the project there and appends to `history.log`; a
/// clean close deletes the directory, a crash leaves it for the next launch.
/// Undo/redo move the stored state without becoming history entries.
class SessionStore : public QObject {
  Q_OBJECT

public:
  struct RecoverableSession {
    QString directoryPath;
    QString projectFilePath;
    qint64 startedAtNs = 0;
    QString startedAtLabel; // HH:mm:ss, local time
    int trackCount = 0;
    int clipCount = 0;
  };

  explicit SessionStore(QString rootDirectory, QObject *parent = nullptr);
  ~SessionStore() override;

  /// `/tmp` unless AUDIOEDITOR_SESSION_ROOT overrides it (tests set it).
  static QString defaultRootDirectory();
  static QString projectFileName();
  static QString projectFilePathIn(const QString &directoryPath);

  /// Crashed sessions in `rootDirectory`, newest first.
  static QList<RecoverableSession> listRecoverable(const QString &rootDirectory);

  bool begin(const TimelineDocument *timeline, qint64 startedAtNs = 0);
  void end();
  bool isActive() const { return m_timeline != nullptr; }
  QString directoryPath() const { return m_journal.directoryPath(); }
  QString projectFilePath() const { return m_journal.stateFilePath(); }

  bool record(TimelineHistoryEventKind kind, const QString &text);

  void setProjectSettings(const QString &primarySourcePath, const QString &metadataSourcePath,
                          const CommonUi::AudioMetadata &metadataSnapshot,
                          bool hasMetadataSnapshot, int clippingPolicy,
                          int exportBitDepth = 0);

private:
  bool writeProject(QString *error);

  const TimelineDocument *m_timeline = nullptr;
  QString m_primarySourcePath;
  QString m_metadataSourcePath;
  CommonUi::AudioMetadata m_metadataSnapshot;
  bool m_hasMetadataSnapshot = false;
  int m_clippingPolicy = 0;
  int m_exportBitDepth = 0;
  CommonUi::SessionJournal m_journal;
  QMetaObject::Connection m_subscription;
};
