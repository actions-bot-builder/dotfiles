#pragma once

#include "soundboard_core.hpp"

#include <QSet>
#include <QWidget>

// Widget showing the active keyboard mapping.

class QPainter;

class KeyboardMapWidget final : public QWidget {
    Q_OBJECT

public:
    explicit KeyboardMapWidget(QWidget *parent = nullptr);

    void setMappings(const QMap<QString, SoundMapping> &mappings,
                     const QString &toggleMidiKey = {},
                     const QString &destinationMidiKey = {},
                     const QString &activeProfile = {});
    void setPlaying(const QSet<QString> &playingKeys);
    void setHoveredKey(const QString &key);
    QString hoveredKey() const;
    QString padMappingKey(int note) const;
    QString controlMappingKey(int control) const;
    bool isMapped(const QString &key) const;
    bool isToggleKey(const QString &key) const;
    QString toggleLabel(const QString &key) const;
    QString mappingLabel(const QString &key) const;

signals:
    void keyClicked(int channel, int note);
    void controlClicked(int channel, int control, int value);

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    static constexpr int kKeyboardChannel = 0;
    static constexpr int kFirstNote = 48;
    static constexpr int kKeyCount = 25;
    static constexpr int kPadChannel = 9;
    static constexpr int kControlChannel = 0;

    QRectF controlArea() const;
    QRectF padArea() const;
    QRectF keyboardArea() const;
    QMap<int, QRectF> whiteKeyRects() const;
    QMap<int, QRectF> blackKeyRects(const QMap<int, QRectF> &whiteRects) const;
    void drawControl(QPainter &painter, const QRectF &rect, const QString &key,
                     bool knob) const;
    void drawLabel(QPainter &painter, const QRectF &rect, const QString &text,
                   const QColor &colour) const;

    QMap<QString, SoundMapping> mappings_;
    QString toggleMidiKey_;
    QString destinationMidiKey_;
    QString activeProfile_ = QStringLiteral("Default");
    QSet<QString> playingKeys_;
    QString hoveredKey_;
};