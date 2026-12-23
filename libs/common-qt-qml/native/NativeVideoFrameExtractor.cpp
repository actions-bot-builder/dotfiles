#include "NativeVideoFrameExtractor.h"

#include "common-qt/async_video_frame_extractor.h"

#include <QBuffer>
#include <QImage>
#include <QImageWriter>

namespace {

/// A frame is bounded by `maxWidth`, so a larger payload means the tool ignored
/// the scale filter; refuse it instead of handing QML an unbounded string.
constexpr int kMaximumFrameBytes = 16 * 1024 * 1024;

QVariantMap failure(const QString &error) {
    return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), error}};
}

QVariantMap frameToMap(const QImage &image) {
    if (image.isNull()) {
        return failure(QStringLiteral("Could not extract a video frame"));
    }
    QByteArray png;
    QBuffer buffer(&png);
    if (!buffer.open(QIODevice::WriteOnly)) {
        return failure(QStringLiteral("Could not encode the extracted frame"));
    }
    QImageWriter writer(&buffer, "PNG");
    if (!writer.write(image)) {
        return failure(QStringLiteral("Could not encode the extracted frame"));
    }
    if (png.size() > kMaximumFrameBytes) {
        return failure(QStringLiteral("Extracted frame exceeds the %1 byte limit")
                           .arg(kMaximumFrameBytes));
    }
    return {{QStringLiteral("ok"), true},
            {QStringLiteral("dataUrl"),
             QStringLiteral("data:image/png;base64,%1").arg(QString::fromLatin1(png.toBase64()))},
            {QStringLiteral("width"), image.width()},
            {QStringLiteral("height"), image.height()}};
}

} // namespace

NativeVideoFrameExtractor::NativeVideoFrameExtractor(QObject *parent)
    : QObject(parent), m_extractor(new CommonUi::AsyncVideoFrameExtractor(this)) {
    connect(m_extractor, &CommonUi::AsyncVideoFrameExtractor::frameReady, this,
            [this](const QString &filePath, double positionSeconds, const QImage &image) {
                emit frameReady(filePath, positionSeconds, frameToMap(image));
            });
}

NativeVideoFrameExtractor::~NativeVideoFrameExtractor() = default;

void NativeVideoFrameExtractor::extractFrame(const QString &filePath, double positionSeconds,
                                             int maxWidth) {
    m_extractor->extractFrame(filePath, positionSeconds, maxWidth);
}

void NativeVideoFrameExtractor::cancel() {
    m_extractor->cancel();
}
