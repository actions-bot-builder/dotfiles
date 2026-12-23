#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include <QObject>
#include <QStringList>

#include <common-qt/text_file_codec.h>

class NativeTextFileCodec : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(NativeTextFileCodec)
    Q_PROPERTY(QString text READ text WRITE setText NOTIFY textChanged)
    Q_PROPERTY(QStringList lines READ lines NOTIFY textChanged)
    Q_PROPERTY(QString encodingName READ encodingName NOTIFY codecChanged)
    Q_PROPERTY(QString encodedEncodingName READ encodedEncodingName NOTIFY textChanged)
    Q_PROPERTY(bool changesEncoding READ changesEncoding NOTIFY textChanged)
    Q_PROPERTY(bool isUtf8 READ isUtf8 NOTIFY codecChanged)
    Q_PROPERTY(bool hasBom READ hasBom NOTIFY codecChanged)
    Q_PROPERTY(QString defaultLineEnding READ defaultLineEnding NOTIFY codecChanged)
    Q_PROPERTY(bool hasMixedLineEndings READ hasMixedLineEndings NOTIFY codecChanged)
    Q_PROPERTY(int endingCount READ endingCount NOTIFY codecChanged)
    Q_PROPERTY(bool valid READ isValid NOTIFY codecChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged)
    Q_PROPERTY(QString filePath READ filePath NOTIFY filePathChanged)

public:
    explicit NativeTextFileCodec(QObject *parent = nullptr);

    QString text() const;
    void setText(const QString &text);
    QStringList lines() const;
    QString encodingName() const;
    QString encodedEncodingName() const;
    bool changesEncoding() const;
    bool isUtf8() const;
    bool hasBom() const;
    QString defaultLineEnding() const;
    bool hasMixedLineEndings() const;
    int endingCount() const;
    bool isValid() const;
    QString errorMessage() const;
    QString filePath() const;

    Q_INVOKABLE bool decode(const QByteArray &bytes);
    Q_INVOKABLE QString displayText(const QByteArray &bytes) const;
    Q_INVOKABLE bool isValidUtf8(const QByteArray &bytes) const;
    Q_INVOKABLE QByteArray encode(const QString &text) const;
    Q_INVOKABLE bool loadFile(const QString &path);
    Q_INVOKABLE bool saveFile(const QString &path);

signals:
    void textChanged();
    void codecChanged();
    void errorMessageChanged();
    void filePathChanged();

private:
    bool decodeBytes(const QByteArray &bytes, const QString &sourcePath);
    void setErrorMessage(const QString &message);

    CommonUi::TextFileCodec m_codec;
    QString m_text;
    QString m_errorMessage;
    QString m_filePath;
    bool m_valid = false;
};
