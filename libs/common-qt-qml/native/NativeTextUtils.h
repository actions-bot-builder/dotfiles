#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

class NativeTextUtils final : public QObject {
    Q_OBJECT

public:
    explicit NativeTextUtils(QObject *parent = nullptr);

    Q_INVOKABLE QString caseFold(const QString &text) const;
    Q_INVOKABLE QStringList searchTokens(const QString &query) const;
    Q_INVOKABLE QString stripHtml(const QString &html) const;
};
