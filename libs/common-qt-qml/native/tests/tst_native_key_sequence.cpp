#include "../NativeKeySequence.h"

#include <QTest>

class NativeKeySequenceTest final : public QObject {
    Q_OBJECT

private slots:
    void formatsModifiersAndKeys();
    void fallsBackToEventText();
};

void NativeKeySequenceTest::formatsModifiersAndKeys() {
    const NativeKeySequence keys;
    QCOMPARE(keys.portableChord(Qt::Key_K, Qt::ControlModifier, {}),
             QStringLiteral("Ctrl+K"));
    QCOMPARE(keys.portableChord(Qt::Key_C, Qt::ControlModifier, {}),
             QStringLiteral("Ctrl+C"));
    QCOMPARE(keys.portableChord(Qt::Key_X,
                                Qt::ControlModifier | Qt::ShiftModifier, {}),
             QStringLiteral("Ctrl+Shift+X"));
    QCOMPARE(keys.portableChord(Qt::Key_F1, Qt::NoModifier, {}),
             QStringLiteral("F1"));
    QCOMPARE(keys.portableChord(Qt::Key_Plus, Qt::ControlModifier, {}),
             QStringLiteral("Ctrl++"));
}

void NativeKeySequenceTest::fallsBackToEventText() {
    const NativeKeySequence keys;
    QCOMPARE(keys.portableChord(Qt::Key_unknown, Qt::NoModifier,
                                QStringLiteral("x")),
             QStringLiteral("X"));
}

QTEST_APPLESS_MAIN(NativeKeySequenceTest)

#include "tst_native_key_sequence.moc"
