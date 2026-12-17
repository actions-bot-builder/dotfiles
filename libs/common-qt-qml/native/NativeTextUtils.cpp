#include "NativeTextUtils.h"

#include <common-qt/text_utils.h>

NativeTextUtils::NativeTextUtils(QObject *parent) : QObject(parent) {}

QString NativeTextUtils::caseFold(const QString &text) const {
    return text.toCaseFolded();
}

QStringList NativeTextUtils::searchTokens(const QString &query) const {
    QStringList tokens;
    QString token;
    bool quoted = false;
    bool escaped = false;

    const auto flush = [&tokens, &token]() {
        if (!token.isEmpty()) {
            tokens.append(token.toCaseFolded());
            token.clear();
        }
    };

    for (const QChar character : query) {
        if (escaped) {
            token.append(character);
            escaped = false;
        } else if (quoted && character == QLatin1Char('\\')) {
            escaped = true;
        } else if (character == QLatin1Char('"')) {
            quoted = !quoted;
        } else if (!quoted && character.isSpace()) {
            flush();
        } else {
            token.append(character);
        }
    }
    if (escaped) {
        token.append(QLatin1Char('\\'));
    }
    flush();
    return tokens;
}

QString NativeTextUtils::stripHtml(const QString &html) const {
    return CommonUi::Text::stripHtml(html);
}
