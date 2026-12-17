/*
    SPDX-FileCopyrightText: 2026 CommonUI contributors
    SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "../thumbnaillayout.h"

#include <QtTest>

using namespace KWin::PinnedThumbnail;

class ThumbnailLayoutTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void positionsThumbnailsAtBottomRightAndPreservesAspectRatio();
    void shrinksStackToFitUsableHeight();
    void rejectsEmptyOrInvalidInputs();
};

void ThumbnailLayoutTest::positionsThumbnailsAtBottomRightAndPreservesAspectRatio()
{
    const QVector<QRectF> rects = calculateLayout(
        {{1600, 900}, {800, 600}}, QRectF(0, 0, 800, 600), 240, 8, 16);

    QCOMPARE(rects.size(), 2);
    QCOMPARE(rects.at(0).width(), 240.0);
    QCOMPARE(rects.at(0).height(), 135.0);
    QCOMPARE(rects.at(0).right(), 784.0);
    QCOMPARE(rects.at(0).bottom(), 584.0);
    QCOMPARE(rects.at(1).right(), 784.0);
    QCOMPARE(rects.at(0).top() - rects.at(1).bottom(), 8.0);
    QCOMPARE(rects.at(0).height() / rects.at(0).width(), 900.0 / 1600.0);
    QCOMPARE(rects.at(1).height() / rects.at(1).width(), 600.0 / 800.0);
}

void ThumbnailLayoutTest::shrinksStackToFitUsableHeight()
{
    const QVector<QRectF> rects = calculateLayout(
        {{1920, 1080}, {1280, 720}}, QRectF(0, 0, 500, 300), 400, 10, 10);

    QCOMPARE(rects.size(), 2);
    QVERIFY(rects.at(0).top() >= 10);
    QVERIFY(rects.at(1).top() >= 10);
    QVERIFY(rects.at(0).right() <= 490);
    QVERIFY(rects.at(1).right() <= 490);
    QCOMPARE(rects.at(0).top() - rects.at(1).bottom(), 10.0);
    QVERIFY(rects.at(1).top() >= 10);
}

void ThumbnailLayoutTest::rejectsEmptyOrInvalidInputs()
{
    QVERIFY(calculateLayout({}, QRectF(0, 0, 800, 600), 240, 8, 16).isEmpty());
    QVERIFY(calculateLayout({{0, 100}}, QRectF(0, 0, 800, 600), 240, 8, 16).isEmpty());
    QVERIFY(calculateLayout({{100, 100}}, QRectF(0, 0, 20, 20), 240, 8, 16).isEmpty());
}

QTEST_APPLESS_MAIN(ThumbnailLayoutTest)

#include "tst_thumbnaillayout.moc"
