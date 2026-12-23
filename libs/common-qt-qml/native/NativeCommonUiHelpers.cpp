#include "NativeCommonUiHelpers.h"

#include <common-qt/color_utils.h>
#include <common-qt/date_utils.h>
#include <common-qt/path_utils.h>
#include <common-qt/text_utils.h>
#include <common-qt/tag_names.h>
#include <common-qt/theme.h>
#include <common-qt/tree_utils.h>

#include <QColor>
#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QFont>
#include <QRegularExpression>
#include <QSet>
#include <QTextDocumentFragment>

NativeCommonUiHelpers::NativeCommonUiHelpers(QObject *parent) : QObject(parent) {}

QStringList NativeCommonUiHelpers::normalizeTags(const QStringList &tags) const {
    return CommonUi::normalizeTags(tags);
}

QStringList NativeCommonUiHelpers::sortTagList(const QStringList &tags) const {
    return CommonUi::sortTagList(tags);
}

QVariant NativeCommonUiHelpers::parseHexColor(const QString &text) const {
    const auto color = CommonUi::ColorUtils::parseHexColor(text);
    return color ? QVariant::fromValue(*color) : QVariant();
}

QString NativeCommonUiHelpers::toHexString(const QColor &color) const {
    return CommonUi::ColorUtils::toHexString(color);
}

QColor NativeCommonUiHelpers::accessibleTextColor(const QColor &background) const {
    return CommonUi::ColorUtils::accessibleTextColor(background);
}

QColor NativeCommonUiHelpers::contrastTextColor(const QColor &background,
                                                const QColor &primary,
                                                const QColor &onAccent) const {
    return CommonUi::ColorUtils::contrastTextColor(background, primary, onAccent);
}

QColor NativeCommonUiHelpers::lighten(const QColor &color, qreal amount) const {
    return CommonUi::ColorUtils::lighten(color, amount);
}

QColor NativeCommonUiHelpers::darken(const QColor &color, qreal amount) const {
    return CommonUi::ColorUtils::darken(color, amount);
}

QVariantMap NativeCommonUiHelpers::tagStyle(const QString &tag) const {
    const CommonUi::TagStyle style = CommonUi::getTagStyle(tag);
    return {{QStringLiteral("background"), style.bg},
            {QStringLiteral("border"), style.border},
            {QStringLiteral("text"), style.text}};
}

QString NativeCommonUiHelpers::stripHtml(const QString &html) const {
    return CommonUi::Text::stripHtml(html);
}

QString NativeCommonUiHelpers::decodeEntities(const QString &text) const {
    return QTextDocumentFragment::fromHtml(text).toPlainText();
}

QString NativeCommonUiHelpers::elideRight(const QString &text, const QFont &font,
                                          int width) const {
    return CommonUi::Text::elideRight(text, font, width);
}

QString NativeCommonUiHelpers::compactCount(qint64 count) const {
    return CommonUi::Text::compactCount(count);
}

QString NativeCommonUiHelpers::formatClockSeconds(qint64 seconds) const {
    return CommonUi::Text::formatClockSeconds(seconds);
}

QString NativeCommonUiHelpers::caseFold(const QString &text) const {
    return text.toCaseFolded();
}

QString NativeCommonUiHelpers::alphanumericKey(const QString &text) const {
    return CommonUi::Text::alphanumericKey(text);
}

QStringList NativeCommonUiHelpers::sanitizedWords(const QString &text) const {
    return CommonUi::Text::sanitizedWords(text);
}

bool NativeCommonUiHelpers::startsWithTitleWords(const QString &candidate,
                                                  const QStringList &titleWords) const {
    return CommonUi::Text::startsWithTitleWords(candidate, titleWords);
}

bool NativeCommonUiHelpers::nameMatchesTitle(const QString &candidate,
                                             const QString &title) const {
    return CommonUi::Text::nameMatchesTitle(candidate, title);
}

bool NativeCommonUiHelpers::isLetterOrNumber(const QString &character) const {
    const QVector<uint> codePoints = character.toUcs4();
    return codePoints.size() == 1 && QChar::isLetterOrNumber(codePoints.first());
}

QVariantList NativeCommonUiHelpers::findHighlightSpans(const QString &text,
                                                       const QJSValue &terms) const {
    QVector<CommonUi::Text::HighlightTerm> nativeTerms;
    const int count = terms.isArray() ? terms.property(QStringLiteral("length")).toInt() : 0;
    nativeTerms.reserve(count);
    for (int index = 0; index < count; ++index) {
        const QJSValue value = terms.property(index);
        CommonUi::Text::HighlightTerm term;
        if (value.isString()) {
            term.text = value.toString();
            nativeTerms.append(std::move(term));
            continue;
        }

        const QJSValue regex = value.property(QStringLiteral("regex"));
        QString pattern;
        QString flags;
        if (regex.isRegExp()) {
            pattern = regex.property(QStringLiteral("source")).toString();
            if (regex.property(QStringLiteral("ignoreCase")).toBool()) flags += QLatin1Char('i');
            if (regex.property(QStringLiteral("multiline")).toBool()) flags += QLatin1Char('m');
            if (regex.property(QStringLiteral("dotAll")).toBool()) flags += QLatin1Char('s');
            if (regex.property(QStringLiteral("unicode")).toBool()) flags += QLatin1Char('u');
        } else {
            const QJSValue regexPattern = value.property(QStringLiteral("regexPattern"));
            const QJSValue regexFlags = value.property(QStringLiteral("regexFlags"));
            if (regexPattern.isString()) pattern = regexPattern.toString();
            if (regexFlags.isString()) flags = regexFlags.toString();
        }
        if (!pattern.isEmpty()) {
            QRegularExpression::PatternOptions options;
            if (flags.contains(QLatin1Char('i'))) options |= QRegularExpression::CaseInsensitiveOption;
            if (flags.contains(QLatin1Char('m'))) options |= QRegularExpression::MultilineOption;
            if (flags.contains(QLatin1Char('s'))) options |= QRegularExpression::DotMatchesEverythingOption;
            if (flags.contains(QLatin1Char('u'))) options |= QRegularExpression::UseUnicodePropertiesOption;
            term.regex = QRegularExpression(pattern, options);
            if (!term.regex.isValid()) {
                term.regex = {};
            }
        }
        term.text = value.property(QStringLiteral("text")).toString();
        term.caseSensitive = value.property(QStringLiteral("caseSensitive")).toBool();
        nativeTerms.append(std::move(term));
    }

    QVariantList result;
    const auto spans = CommonUi::Text::findHighlightSpans(text, nativeTerms);
    result.reserve(spans.size());
    for (const CommonUi::Text::HighlightSpan &span : spans) {
        result.append(QVariantMap{{QStringLiteral("start"), span.start},
                                  {QStringLiteral("length"), span.length}});
    }
    return result;
}

QString NativeCommonUiHelpers::homePath() const { return QDir::homePath(); }

QString NativeCommonUiHelpers::environmentVariable(const QString &name) const {
    const QByteArray key = name.toLocal8Bit();
    return qEnvironmentVariable(key.constData());
}

QString NativeCommonUiHelpers::expandHome(const QString &path) const {
    return CommonUi::PathUtils::expandHome(path);
}

QString NativeCommonUiHelpers::expandUserPath(const QString &path) const {
    return CommonUi::PathUtils::expandUserPath(path);
}

QString NativeCommonUiHelpers::expandPath(const QString &path) const {
    return CommonUi::PathUtils::expand(path);
}

QString NativeCommonUiHelpers::cleanCanonical(const QString &path) const {
    return CommonUi::PathUtils::cleanCanonical(path);
}

QString NativeCommonUiHelpers::cleanPath(const QString &path) const {
    const QString trimmed = path.trimmed();
    return trimmed.isEmpty() ? QString() : QDir::cleanPath(trimmed);
}

QString NativeCommonUiHelpers::toDisplay(const QString &path) const {
    return CommonUi::PathUtils::toDisplay(path);
}

QString NativeCommonUiHelpers::formatBytes(quint64 bytes) const {
    return CommonUi::PathUtils::formatBytes(bytes);
}

QString NativeCommonUiHelpers::buildAsciiTree(const QJSValue &paths) const {
    QList<QPair<QString, bool>> entries;
    const int count = paths.isArray() ? paths.property(QStringLiteral("length")).toInt() : 0;
    entries.reserve(count);
    for (int index = 0; index < count; ++index) {
        const QJSValue entry = paths.property(index);
        const QVariant converted = entry.toVariant();
        if (entry.isArray() || converted.metaType().id() == QMetaType::QVariantList) {
            const QVariantList pair = converted.toList();
            if (pair.size() >= 2) {
                entries.append({pair.value(0).toString(), pair.value(1).toBool()});
            }
        } else {
            const QVariantMap object = converted.toMap();
            entries.append({object.value(QStringLiteral("path")).toString(),
                            object.value(QStringLiteral("isDir")).toBool()});
        }
    }
    return CommonUi::TreeUtils::buildAsciiTree(entries);
}

QStringList NativeCommonUiHelpers::buildIgnorePatterns(const QJSValue &rootPaths,
                                                       const QJSValue &excludedPaths) const {
    QStringList roots;
    QSet<QString> excludedSet;
    const int rootCount = rootPaths.isArray()
                              ? rootPaths.property(QStringLiteral("length")).toInt() : 0;
    for (int index = 0; index < rootCount; ++index) {
        roots.append(rootPaths.property(index).toString());
    }
    const int excludedCount = excludedPaths.isArray()
                                  ? excludedPaths.property(QStringLiteral("length")).toInt() : 0;
    for (int index = 0; index < excludedCount; ++index) {
        excludedSet.insert(excludedPaths.property(index).toString());
    }
    return CommonUi::TreeUtils::buildIgnorePatterns(roots, excludedSet);
}

QVariantList NativeCommonUiHelpers::readDirectoryEntries(const QString &path) const {
    QVariantList result;
    for (const CommonUi::DirectoryEntry &entry : CommonUi::TreeUtils::readDirectoryEntries(path)) {
        result.append(QVariantMap{{QStringLiteral("path"), entry.path},
                                  {QStringLiteral("name"), entry.name},
                                  {QStringLiteral("isDir"), entry.isDir}});
    }
    return result;
}

QString NativeCommonUiHelpers::todayIso() const {
    return CommonUi::Dates::today().toString(Qt::ISODate);
}

QString NativeCommonUiHelpers::dayIso(const QString &value) const {
    const QDate date = CommonUi::Dates::day(value);
    return date.isValid() ? date.toString(Qt::ISODate) : QString();
}

QVariant NativeCommonUiHelpers::instantEpochMilliseconds(const QString &value) const {
    const QDateTime instant = CommonUi::Dates::instant(value);
    return instant.isValid() ? QVariant::fromValue(instant.toMSecsSinceEpoch()) : QVariant();
}

QString NativeCommonUiHelpers::dayMonthYear(const QString &value) const {
    return CommonUi::Dates::dayMonthYear(value);
}
