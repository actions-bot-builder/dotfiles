#include "NativeTextUtils.h"

#include <common-qt/search_tokens.h>
#include <common-qt/text_utils.h>

NativeTextUtils::NativeTextUtils(QObject *parent) : QObject(parent) {}

QString NativeTextUtils::caseFold(const QString &text) const {
    return text.toCaseFolded();
}

QStringList NativeTextUtils::searchTokens(const QString &query) const {
    return CommonUi::Text::searchTokens(query);
}

QString NativeTextUtils::stripHtml(const QString &html) const {
    return CommonUi::Text::stripHtml(html);
}
