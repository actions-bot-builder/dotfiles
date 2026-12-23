#pragma once

#include <QThread>
#include <QVector>

// MIDI port discovery and listener.

struct MidiPortInfo {
    QString name;
    int client = -1;
    int port = -1;
};

class MidiListener final : public QThread {
    Q_OBJECT

public:
    explicit MidiListener(QString portName, QObject *parent = nullptr);
    ~MidiListener() override;

    static QVector<MidiPortInfo> availablePorts();

public slots:
    void stop();

signals:
    void noteReceived(int channel, int note);
    void controlReceived(int channel, int control, int value);
    void listenerError(const QString &message);

protected:
    void run() override;

private:
    QString portName_;
};