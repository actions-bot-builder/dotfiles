/*
    SPDX-FileCopyrightText: 2026 CommonUI contributors
    SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "thumbnaillayout.h"

#include <algorithm>

namespace KWin::PinnedThumbnail
{

QVector<QRectF> calculateLayout(const QVector<QSizeF> &sourceSizes,
                                const QRectF &availableArea,
                                qreal maximumWidth,
                                qreal spacing,
                                qreal margin)
{
    if (sourceSizes.isEmpty() || availableArea.isEmpty() || maximumWidth <= 0) {
        return {};
    }

    const qreal safeMargin = std::max<qreal>(0, margin);
    const QRectF contentArea = availableArea.adjusted(safeMargin, safeMargin,
                                                       -safeMargin, -safeMargin);
    if (contentArea.isEmpty()) {
        return {};
    }

    qreal maximumSourceWidth = 0;
    qreal totalSourceHeight = 0;
    for (const QSizeF &size : sourceSizes) {
        if (size.width() <= 0 || size.height() <= 0) {
            return {};
        }
        maximumSourceWidth = std::max(maximumSourceWidth, size.width());
        totalSourceHeight += size.height();
    }

    qreal effectiveSpacing = std::max<qreal>(0, spacing);
    if (sourceSizes.size() > 1) {
        const qreal maximumSpacing = contentArea.height() / (2 * (sourceSizes.size() - 1));
        effectiveSpacing = std::min(effectiveSpacing, maximumSpacing);
    }

    const qreal gapsHeight = effectiveSpacing * (sourceSizes.size() - 1);
    const qreal availableThumbnailHeight = contentArea.height() - gapsHeight;
    const qreal widthScale = std::min(maximumWidth, contentArea.width()) / maximumSourceWidth;
    const qreal heightScale = availableThumbnailHeight / totalSourceHeight;
    const qreal scale = std::min(widthScale, heightScale);
    if (scale <= 0) {
        return {};
    }

    QVector<QRectF> result;
    result.reserve(sourceSizes.size());

    qreal bottom = contentArea.bottom();
    for (const QSizeF &size : sourceSizes) {
        const QSizeF thumbnailSize = size * scale;
        const QRectF rect(contentArea.right() - thumbnailSize.width(),
                          bottom - thumbnailSize.height(),
                          thumbnailSize.width(), thumbnailSize.height());
        result.append(rect);
        bottom = rect.top() - effectiveSpacing;
    }

    return result;
}

} // namespace KWin::PinnedThumbnail
