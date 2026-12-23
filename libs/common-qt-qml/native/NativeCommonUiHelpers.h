#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include <QColor>
#include <QFont>
#include <QObject>
#include <QJSValue>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

class NativeCommonUiHelpers final : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(Utilities)
    QML_SINGLETON

public:
    explicit NativeCommonUiHelpers(QObject *parent = nullptr);

    Q_INVOKABLE QVariant parseHexColor(const QString &text) const;
    Q_INVOKABLE QString toHexString(const QColor &color) const;
    Q_INVOKABLE QColor accessibleTextColor(const QColor &background) const;
    Q_INVOKABLE QColor contrastTextColor(const QColor &background, const QColor &primary,
                                         const QColor &onAccent) const;
    Q_INVOKABLE QColor lighten(const QColor &color, qreal amount) const;
    Q_INVOKABLE QColor darken(const QColor &color, qreal amount) const;
    Q_INVOKABLE QVariantMap tagStyle(const QString &tag) const;
    Q_INVOKABLE QStringList normalizeTags(const QStringList &tags) const;
    Q_INVOKABLE QStringList sortTagList(const QStringList &tags) const;

    Q_INVOKABLE QString stripHtml(const QString &html) const;
    Q_INVOKABLE QString decodeEntities(const QString &text) const;
    Q_INVOKABLE QString elideRight(const QString &text, const QFont &font, int width) const;
    Q_INVOKABLE QString compactCount(qint64 count) const;
    Q_INVOKABLE QString formatClockSeconds(qint64 seconds) const;
    Q_INVOKABLE QString caseFold(const QString &text) const;
    Q_INVOKABLE QString alphanumericKey(const QString &text) const;
    Q_INVOKABLE QStringList sanitizedWords(const QString &text) const;
    Q_INVOKABLE bool startsWithTitleWords(const QString &candidate,
                                          const QStringList &titleWords) const;
    Q_INVOKABLE bool nameMatchesTitle(const QString &candidate, const QString &title) const;
    Q_INVOKABLE bool isLetterOrNumber(const QString &character) const;
    Q_INVOKABLE QVariantList findHighlightSpans(const QString &text,
                                                const QJSValue &terms) const;

    Q_INVOKABLE QString homePath() const;
    Q_INVOKABLE QString environmentVariable(const QString &name) const;
    Q_INVOKABLE QString expandHome(const QString &path) const;
    Q_INVOKABLE QString expandUserPath(const QString &path) const;
    Q_INVOKABLE QString expandPath(const QString &path) const;
    Q_INVOKABLE QString cleanCanonical(const QString &path) const;
    Q_INVOKABLE QString cleanPath(const QString &path) const;
    Q_INVOKABLE QString toDisplay(const QString &path) const;
    Q_INVOKABLE QString formatBytes(quint64 bytes) const;

    Q_INVOKABLE QString buildAsciiTree(const QJSValue &paths) const;
    Q_INVOKABLE QStringList buildIgnorePatterns(const QJSValue &rootPaths,
                                                const QJSValue &excludedPaths) const;
    Q_INVOKABLE QVariantList readDirectoryEntries(const QString &path) const;

    Q_INVOKABLE QString todayIso() const;
    Q_INVOKABLE QString dayIso(const QString &value) const;
    Q_INVOKABLE QVariant instantEpochMilliseconds(const QString &value) const;
    Q_INVOKABLE QString dayMonthYear(const QString &value) const;
};
