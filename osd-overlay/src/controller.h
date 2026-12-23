#pragma once

#include <QList>
#include <QObject>
#include <QString>

// Controller and mode enum for OSD overlays.

class MediaOsd;
class MicOsd;
class PipeSource;
class QTimer;

/// Owns the overlay windows for one mode and routes pipe commands to them.
class OsdController : public QObject
{
    Q_OBJECT

public:
    enum class Mode {
        Mic,
        Media,
    };

    explicit OsdController(QObject *parent = nullptr);

    bool start(Mode mode, bool forceShow, QString *error);

private:
    void handleMicLine(const QString &line);
    void handleMediaLine(const QString &line);
    void setMicMuted(bool muted);
    static bool queryMicMuted();

    Mode mode_ = Mode::Mic;
    /// `--show` keeps the process alive so the overlay can be inspected by eye.
    bool forceShow_ = false;
    QList<MicOsd *> micWindows_;
    QList<MediaOsd *> mediaWindows_;
    PipeSource *pipe_ = nullptr;
    QTimer *idleTimer_ = nullptr;
    /// Watches the flag the signal handlers set; see quit_signal.h.
    QTimer *shutdownTimer_ = nullptr;
};
