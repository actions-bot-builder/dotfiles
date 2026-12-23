#include "NativeTextFileCodec.h"

#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

NativeTextFileCodec::NativeTextFileCodec(QObject *parent)
    : QObject(parent) {}

QString NativeTextFileCodec::text() const {
    return m_text;
}

void NativeTextFileCodec::setText(const QString &text) {
    if (m_text == text) {
        return;
    }
    m_text = text;
    emit textChanged();
}

QStringList NativeTextFileCodec::lines() const {
    return m_text.split(QLatin1Char('\n'));
}

QString NativeTextFileCodec::encodingName() const {
    return m_codec.encodingName();
}

QString NativeTextFileCodec::encodedEncodingName() const {
    return m_codec.encodedEncodingName(m_text);
}

bool NativeTextFileCodec::changesEncoding() const {
    return m_codec.changesEncoding(m_text);
}

bool NativeTextFileCodec::isUtf8() const {
    return m_codec.isUtf8();
}

bool NativeTextFileCodec::hasBom() const {
    return m_codec.hasBom();
}

QString NativeTextFileCodec::defaultLineEnding() const {
    return m_codec.defaultLineEnding();
}

bool NativeTextFileCodec::hasMixedLineEndings() const {
    return m_codec.hasMixedLineEndings();
}

int NativeTextFileCodec::endingCount() const {
    return m_codec.endingCount();
}

bool NativeTextFileCodec::isValid() const {
    return m_valid;
}

QString NativeTextFileCodec::errorMessage() const {
    return m_errorMessage;
}

QString NativeTextFileCodec::filePath() const {
    return m_filePath;
}

bool NativeTextFileCodec::decode(const QByteArray &bytes) {
    return decodeBytes(bytes, QString());
}

QString NativeTextFileCodec::displayText(const QByteArray &bytes) const {
    return CommonUi::TextFileCodec::displayText(bytes);
}

bool NativeTextFileCodec::isValidUtf8(const QByteArray &bytes) const {
    return CommonUi::TextFileCodec::isValidUtf8(bytes);
}

QByteArray NativeTextFileCodec::encode(const QString &text) const {
    return m_codec.encode(text);
}

bool NativeTextFileCodec::loadFile(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        setErrorMessage(file.errorString());
        return false;
    }

    const QByteArray bytes = file.readAll();
    if (file.error() != QFileDevice::NoError) {
        setErrorMessage(file.errorString());
        return false;
    }
    return decodeBytes(bytes, QFileInfo(path).absoluteFilePath());
}

bool NativeTextFileCodec::saveFile(const QString &path) {
    const QByteArray bytes = m_codec.encode(m_text);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        setErrorMessage(file.errorString());
        return false;
    }
    if (file.write(bytes) != bytes.size()) {
        setErrorMessage(file.errorString());
        file.cancelWriting();
        return false;
    }
    if (!file.commit()) {
        setErrorMessage(file.errorString());
        return false;
    }

    decodeBytes(bytes, QFileInfo(path).absoluteFilePath());
    return true;
}

bool NativeTextFileCodec::decodeBytes(const QByteArray &bytes, const QString &sourcePath) {
    CommonUi::TextFileCodec codec;
    QString error;
    if (!CommonUi::TextFileCodec::decode(bytes, &codec, &error)) {
        setErrorMessage(error);
        return false;
    }

    const bool textChangedValue = m_text != codec.text();
    const bool pathChangedValue = m_filePath != sourcePath;
    m_codec = codec;
    m_text = codec.text();
    m_valid = true;
    if (textChangedValue) {
        emit textChanged();
    }
    emit codecChanged();
    if (pathChangedValue) {
        m_filePath = sourcePath;
        emit filePathChanged();
    }
    setErrorMessage(QString());
    return true;
}

void NativeTextFileCodec::setErrorMessage(const QString &message) {
    if (m_errorMessage == message) {
        return;
    }
    m_errorMessage = message;
    emit errorMessageChanged();
}
