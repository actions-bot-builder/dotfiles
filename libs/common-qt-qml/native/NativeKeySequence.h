#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include <QObject>
#include <QString>

/// Formats a key event as a portable QKeySequence chord. The QML recorder used
/// to carry its own key-name table; QKeySequence already knows every key name
/// and modifier order, and matches what the C++ shortcut code writes.
class NativeKeySequence final : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(NativeKeySequence)
    QML_SINGLETON

public:
    explicit NativeKeySequence(QObject *parent = nullptr);

    Q_INVOKABLE QString portableChord(int key, int modifiers,
                                      const QString &fallbackText) const;
};
