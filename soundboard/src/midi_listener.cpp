#include "midi_listener.hpp"

#include <alsa/asoundlib.h>

namespace {
QString alsaError(const QString &operation, int error)
{
    return QStringLiteral("%1: %2").arg(operation, QString::fromLocal8Bit(snd_strerror(error)));
}
} // namespace

MidiListener::MidiListener(QString portName, QObject *parent)
    : QThread(parent)
    , portName_(std::move(portName))
{
}

MidiListener::~MidiListener()
{
    stop();
}

QVector<MidiPortInfo> MidiListener::availablePorts()
{
    QVector<MidiPortInfo> ports;
    snd_seq_t *sequence = nullptr;
    if (snd_seq_open(&sequence, "default", SND_SEQ_OPEN_INPUT, SND_SEQ_NONBLOCK) < 0)
        return ports;

    snd_seq_client_info_t *clientInfo = nullptr;
    snd_seq_port_info_t *portInfo = nullptr;
    snd_seq_client_info_alloca(&clientInfo);
    snd_seq_port_info_alloca(&portInfo);
    snd_seq_client_info_set_client(clientInfo, -1);
    while (snd_seq_query_next_client(sequence, clientInfo) >= 0) {
        const int client = snd_seq_client_info_get_client(clientInfo);
        snd_seq_port_info_set_client(portInfo, client);
        snd_seq_port_info_set_port(portInfo, -1);
        while (snd_seq_query_next_port(sequence, portInfo) >= 0) {
            const unsigned int capabilities = snd_seq_port_info_get_capability(portInfo);
            if ((capabilities & SND_SEQ_PORT_CAP_READ) == 0
                || (capabilities & SND_SEQ_PORT_CAP_SUBS_READ) == 0)
                continue;
            const int port = snd_seq_port_info_get_port(portInfo);
            const QString clientName = QString::fromLocal8Bit(
                snd_seq_client_info_get_name(clientInfo));
            const QString portName = QString::fromLocal8Bit(snd_seq_port_info_get_name(portInfo));
            ports.append({QStringLiteral("%1: %2 (%3:%4)")
                              .arg(clientName, portName)
                              .arg(client)
                              .arg(port),
                          client, port});
        }
    }
    snd_seq_close(sequence);
    return ports;
}

void MidiListener::run()
{
    const auto ports = availablePorts();
    const auto selected = std::find_if(ports.cbegin(), ports.cend(), [this](const auto &port) {
        return port.name == portName_;
    });
    if (selected == ports.cend()) {
        emit listenerError(QStringLiteral("MIDI port is no longer available: %1").arg(portName_));
        return;
    }

    snd_seq_t *sequence = nullptr;
    int result = snd_seq_open(&sequence, "default", SND_SEQ_OPEN_INPUT, SND_SEQ_NONBLOCK);
    if (result < 0) {
        emit listenerError(alsaError(QStringLiteral("Could not open ALSA sequencer"), result));
        return;
    }
    snd_seq_set_client_name(sequence, "midi-soundboard");
    const int localPort = snd_seq_create_simple_port(
        sequence, "Input", SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE,
        SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
    if (localPort < 0) {
        emit listenerError(alsaError(QStringLiteral("Could not create MIDI input"), localPort));
        snd_seq_close(sequence);
        return;
    }
    result = snd_seq_connect_from(sequence, localPort, selected->client, selected->port);
    if (result < 0) {
        emit listenerError(alsaError(QStringLiteral("Could not connect MIDI input"), result));
        snd_seq_close(sequence);
        return;
    }

    while (!isInterruptionRequested()) {
        int processed = 0;
        while (processed++ < 100 && snd_seq_event_input_pending(sequence, 1) > 0) {
            snd_seq_event_t *event = nullptr;
            if (snd_seq_event_input(sequence, &event) < 0 || !event)
                break;
            if (event->type == SND_SEQ_EVENT_NOTEON && event->data.note.velocity > 0)
                emit noteReceived(event->data.note.channel, event->data.note.note);
            else if (event->type == SND_SEQ_EVENT_CONTROLLER)
                emit controlReceived(event->data.control.channel, event->data.control.param,
                                     event->data.control.value);
        }
        msleep(10);
    }

    snd_seq_disconnect_from(sequence, localPort, selected->client, selected->port);
    snd_seq_close(sequence);
}

void MidiListener::stop()
{
    requestInterruption();
    if (isRunning())
        wait(1500);
}