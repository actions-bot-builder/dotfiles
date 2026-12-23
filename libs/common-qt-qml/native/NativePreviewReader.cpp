#include "NativePreviewReader.h"

#include <common-qt/text_file_codec.h>

#include <QBuffer>
#include <QFile>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QMimeType>
#include <QUrl>
#include <QUuid>

#include <algorithm>

namespace {
constexpr int maximumTextSampleBytes = 1024 * 1024;

QString localPath(const QString &path) {
    if (path.startsWith(QLatin1String("file:"), Qt::CaseInsensitive)) {
        return QUrl(path).toLocalFile();
    }
    return path;
}

QString previewSuffix(QString path) {
    if (path.endsWith(QStringLiteral(".!qB"), Qt::CaseInsensitive)) {
        path.chop(4);
    }
    return QFileInfo(path).suffix().toLower();
}

bool shouldPreviewAsVideo(const QString &path, const QByteArray &sample) {
    const QString suffix = previewSuffix(path);
    if (suffix != QLatin1String("ts") && suffix != QLatin1String("mts")) {
        return false;
    }

    const QMimeType mime = QMimeDatabase().mimeTypeForFile(path, QMimeDatabase::MatchContent);
    if (mime.inherits(QStringLiteral("text/plain"))) {
        return false;
    }
    if (mime.name() != QLatin1String("application/octet-stream") &&
        mime.name() != QLatin1String("application/x-zerosize")) {
        return true;
    }

    if (sample.size() >= 4096) {
        return sample.first(4096).contains('\0');
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return true;
    }
    return file.read(4096).contains('\0');
}

QVariantMap previewError(const QString &message, const QString &detail = QString()) {
    QVariantMap result{{QStringLiteral("kind"), QStringLiteral("error")},
                       {QStringLiteral("message"), message}};
    if (!detail.isEmpty()) {
        result.insert(QStringLiteral("error"), detail);
    }
    return result;
}
} // namespace

NativePreviewReader::NativePreviewReader(QObject *parent) : QObject(parent), m_extractor() {
    connect(&m_extractor, &CommonUi::AsyncVideoFrameExtractor::frameReady, this,
            &NativePreviewReader::onFrameReady);
}

QVariantMap NativePreviewReader::readTextFile(const QString &filePath, int maxBytes) const {
    const QString path = localPath(filePath);
    QFile file(path);
    if (path.isEmpty() || !file.open(QIODevice::ReadOnly)) {
        return previewError(QStringLiteral("Cannot read file"), file.errorString());
    }

    const int limit = std::clamp(maxBytes, 0, maximumTextSampleBytes);
    const QByteArray sample = file.read(limit);
    if (file.error() != QFileDevice::NoError) {
        return previewError(QStringLiteral("Cannot read file"), file.errorString());
    }

    if (shouldPreviewAsVideo(path, sample)) {
        return {{QStringLiteral("kind"), QStringLiteral("video")}};
    }
    CommonUi::TextFileCodec codec;
    if (!CommonUi::TextFileCodec::decode(sample, &codec)) {
        return {{QStringLiteral("kind"), QStringLiteral("binary")},
                {QStringLiteral("message"), QStringLiteral("Binary file preview is not supported")}};
    }

    return {{QStringLiteral("kind"), QStringLiteral("text")},
            {QStringLiteral("text"), codec.text()}};
}

QString NativePreviewReader::requestVideoFrame(const QString &filePath, double positionSeconds,
                                                int maxDimension) {
    m_activeRequestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_activeFilePath = localPath(filePath);
    m_activeOriginalFilePath = filePath;
    m_extractor.extractFrame(m_activeFilePath, positionSeconds, std::clamp(maxDimension, 1, 4096));
    return m_activeRequestId;
}

void NativePreviewReader::cancelVideoFrame(const QString &requestId) {
    if (requestId.isEmpty() || requestId != m_activeRequestId) {
        return;
    }
    m_activeRequestId.clear();
    m_activeFilePath.clear();
    m_activeOriginalFilePath.clear();
    m_extractor.cancel();
}

void NativePreviewReader::onFrameReady(const QString &filePath, double positionSeconds,
                                       const QImage &image) {
    if (m_activeRequestId.isEmpty() || filePath != m_activeFilePath) {
        return;
    }

    const QString requestId = m_activeRequestId;
    const QString originalFilePath = m_activeOriginalFilePath;
    m_activeRequestId.clear();
    m_activeFilePath.clear();
    m_activeOriginalFilePath.clear();

    QVariantMap result;
    if (image.isNull()) {
        result.insert(QStringLiteral("error"), QStringLiteral("Could not load video preview"));
    } else {
        QByteArray png;
        QBuffer buffer(&png);
        if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG")) {
            result.insert(QStringLiteral("error"), QStringLiteral("Could not encode video preview"));
        } else {
            result.insert(QStringLiteral("imageSource"),
                          QStringLiteral("data:image/png;base64,") + QString::fromLatin1(png.toBase64()));
        }
    }
    emit videoFrameReady(requestId, originalFilePath, positionSeconds, result);
}
