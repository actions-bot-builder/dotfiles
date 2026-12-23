/*
    SPDX-FileCopyrightText: 2026 CommonUI contributors
    SPDX-License-Identifier: GPL-3.0-or-later
*/

#pragma once

#include <QRectF>
#include <QSizeF>
#include <QVector>

namespace KWin::PinnedThumbnail
{

QVector<QRectF> calculateLayout(const QVector<QSizeF> &sourceSizes,
                                const QRectF &availableArea,
                                qreal maximumWidth,
                                qreal spacing,
                                qreal margin);

} // namespace KWin::PinnedThumbnail
