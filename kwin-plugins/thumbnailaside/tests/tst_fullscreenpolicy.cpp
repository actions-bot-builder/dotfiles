/*
    SPDX-FileCopyrightText: 2026 CommonUI contributors
    SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "../fullscreenpolicy.h"

#include <QtTest>

using namespace KWin::PinnedThumbnail;

class FullscreenPolicyTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void ignoresFullscreenWindowCoveredByNormalWindow();
    void detectsTopmostFullscreenWindow();
    void ignoresOtherOutputsAndIneligibleWindows();
    void detectsActiveFullscreenWindow();
    void rejectsEmptyStack();
    void suppressesThumbnailWhenWindowIsActive();
    void allowsThumbnailWhenWindowIsNotActive();
    void detectsPaintableThumbnails();
};

static StackWindow window(bool eligible, bool onOutput, bool visible, bool fullscreen,
                          bool active = false)
{
    StackWindow entry;
    entry.eligible = eligible;
    entry.onOutput = onOutput;
    entry.visible = visible;
    entry.fullscreen = fullscreen;
    entry.active = active;
    return entry;
}

void FullscreenPolicyTest::ignoresFullscreenWindowCoveredByNormalWindow()
{
    const QVector<StackWindow> stack{
        window(true, true, true, false),
        window(true, true, true, true),
    };
    QVERIFY(!hasForegroundFullscreen(stack));
}

void FullscreenPolicyTest::detectsTopmostFullscreenWindow()
{
    const QVector<StackWindow> stack{
        window(true, true, true, true),
        window(true, true, true, false),
    };
    QVERIFY(hasForegroundFullscreen(stack));
}

void FullscreenPolicyTest::ignoresOtherOutputsAndIneligibleWindows()
{
    QVERIFY(!hasForegroundFullscreen({
        window(true, false, true, true),
    }));
    QVERIFY(!hasForegroundFullscreen({
        window(false, true, true, true),
        window(true, true, true, false),
    }));
    QVERIFY(!hasForegroundFullscreen({
        window(true, true, false, true),
        window(true, true, true, false),
    }));
    QVERIFY(!hasForegroundFullscreen({
        window(true, false, true, true, true),
        window(true, true, true, false),
    }));
    QVERIFY(!hasForegroundFullscreen({
        window(true, true, false, true, true),
        window(true, true, true, false),
    }));
}

void FullscreenPolicyTest::detectsActiveFullscreenWindow()
{
    // A keep-above window may be stacked over an active fullscreen game; the
    // fullscreen surface is still in use and must keep suppressing thumbnails.
    QVERIFY(hasForegroundFullscreen({
        window(true, true, true, false),
        window(true, true, true, true, true),
    }));
}

void FullscreenPolicyTest::rejectsEmptyStack()
{
    QVERIFY(!hasForegroundFullscreen({}));
}

void FullscreenPolicyTest::suppressesThumbnailWhenWindowIsActive()
{
    QVERIFY(!shouldPaintThumbnail(true));
}

void FullscreenPolicyTest::allowsThumbnailWhenWindowIsNotActive()
{
    QVERIFY(shouldPaintThumbnail(false));
}

void FullscreenPolicyTest::detectsPaintableThumbnails()
{
    QVERIFY(!hasPaintableThumbnail({}));
    QVERIFY(!hasPaintableThumbnail({true}));
    QVERIFY(!hasPaintableThumbnail({true, true}));
    QVERIFY(hasPaintableThumbnail({false}));
    QVERIFY(hasPaintableThumbnail({true, false}));
    QVERIFY(hasPaintableThumbnail({false, true}));
}

QTEST_APPLESS_MAIN(FullscreenPolicyTest)

#include "tst_fullscreenpolicy.moc"
