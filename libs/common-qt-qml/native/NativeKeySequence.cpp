#include "NativeKeySequence.h"

#include <QKeyCombination>
#include <QKeySequence>

NativeKeySequence::NativeKeySequence(QObject *parent) : QObject(parent) {}

QString NativeKeySequence::portableChord(int key, int modifiers,
                                         const QString &fallbackText) const {
    const QKeyCombination combination{Qt::KeyboardModifiers(modifiers),
                                      Qt::Key(key)};
    const QString text =
        QKeySequence(combination).toString(QKeySequence::PortableText);
    return text.isEmpty() ? fallbackText.toUpper() : text;
}
