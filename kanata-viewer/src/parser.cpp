#include "parser.h"
#include <common-qt/prelude.h>
#include <QTextStream>

QString sexprToString(const SExpr &expr) {
    if (expr.isList) {
        QStringList parts;
        parts.reserve(expr.listVal.size());
        for (const auto &item : expr.listVal) {
            parts.append(sexprToString(item));
        }
        return QStringLiteral("(") + parts.join(QLatin1Char(' ')) + QStringLiteral(")");
    }
    return expr.stringVal;
}

KeyCategory classifyAction(const QString &action, const QString &resolved) {
    const QString act = action.trimmed();
    const QString res = resolved.trimmed().toLower();

    if (act == QStringLiteral("_") || act == QStringLiteral("‗") ||
        act == QStringLiteral("≝") || act == QStringLiteral("trans")) {
        return KeyCategory::Trans;
    }
    if (act == QStringLiteral("XX") || act == QStringLiteral("✗") ||
        act == QStringLiteral("∅") || act == QStringLiteral("•") || act == QStringLiteral("none")) {
        return KeyCategory::Noop;
    }

    if (res.contains(QStringLiteral("tap-hold")) ||
        res.contains(QStringLiteral("tap-hold-release")) ||
        res.contains(QStringLiteral("tap-hold-press")) ||
        res.contains(QStringLiteral("homerowmod"))) {
        return KeyCategory::TapHold;
    }

    if (res.startsWith(QStringLiteral("(layer-")) ||
        res.contains(QStringLiteral("layer-while-held")) ||
        res.contains(QStringLiteral("layer-toggle")) ||
        res.contains(QStringLiteral("layer-switch"))) {
        return KeyCategory::LayerNav;
    }

    if (res.contains(QStringLiteral("(cmd ")) || res.startsWith(QStringLiteral("(cmd"))) {
        return KeyCategory::Cmd;
    }

    static const QSet<QString> modifiers = {
        "lmet", "rmet", "lalt", "ralt", "lctl", "rctl", "lsft", "rsft",
        "altgr", "caps", "capslock", "rshift_l", "lmet_mod"
    };

    if (modifiers.contains(act.toLower())) {
        return KeyCategory::Modifier;
    }
    for (const QString &m : modifiers) {
        if (res == m || res == QStringLiteral("(%1)").arg(m)) {
            return KeyCategory::Modifier;
        }
    }

    static const QSet<QString> mediaHw = {
        "volu", "vold", "mute", "pp", "next", "prev", "brup", "brdn",
        "f13", "f14", "f15", "f16", "f17", "f18", "f19", "f20", "f21", "f22",
        "mbck", "mfwd", "mlft", "mrgt", "mmid"
    };

    if (mediaHw.contains(act.toLower())) {
        return KeyCategory::MediaHw;
    }
    static const QStringList mediaSubstrings = {
        QStringLiteral("app_vol"), QStringLiteral("player_"),
        QStringLiteral("quod_"), QStringLiteral("brightness"), QStringLiteral("zoom_")
    };
    for (const QString &s : mediaSubstrings) {
        if (res.contains(s)) {
            return KeyCategory::MediaHw;
        }
    }

    static const QSet<QString> specials = {
        "slck", "prog1", "prog2", "prog3", "prog4", "calc", "file", "mail",
        "srch", "micmute", "f23", "f24"
    };
    if (specials.contains(act.toLower())) {
        return KeyCategory::Special;
    }
    static const QStringList specialSubstrings = {
        QStringLiteral("first_extra"), QStringLiteral("sb_dest"),
        QStringLiteral("sb_prof"), QStringLiteral("mic_toggle"),
        QStringLiteral("pie_menu"), QStringLiteral("overview")
    };
    for (const QString &s : specialSubstrings) {
        if (res.contains(s)) {
            return KeyCategory::Special;
        }
    }

    return KeyCategory::Default;
}

SExprParser::SExprParser(QString content)
    : m_content(std::move(content)), m_pos(0), m_len(m_content.length()) {}

void SExprParser::skipWhitespaceAndComments() {
    while (m_pos < m_len) {
        const QChar c = m_content[m_pos];
        if (c.isSpace()) {
            ++m_pos;
            continue;
        }
        // Kanata line comments require ";;" (single ';' is a valid key token)
        if (c == QLatin1Char(';') && m_pos + 1 < m_len && m_content[m_pos + 1] == QLatin1Char(';')) {
            while (m_pos < m_len && m_content[m_pos] != QLatin1Char('\n')) {
                ++m_pos;
            }
            continue;
        }
        // Block comment #| ... |#
        if (c == QLatin1Char('#') && m_pos + 1 < m_len && m_content[m_pos + 1] == QLatin1Char('|')) {
            m_pos += 2;
            while (m_pos + 1 < m_len) {
                if (m_content[m_pos] == QLatin1Char('|') && m_content[m_pos + 1] == QLatin1Char('#')) {
                    m_pos += 2;
                    break;
                }
                ++m_pos;
            }
            continue;
        }
        break;
    }
}

bool SExprParser::parseSExpr(SExpr &out) {
    skipWhitespaceAndComments();
    if (m_pos >= m_len) {
        return false;
    }

    const QChar c = m_content[m_pos];
    if (c == QLatin1Char('(')) {
        ++m_pos;
        out.isList = true;
        out.listVal.clear();
        out.stringVal.clear();

        while (true) {
            skipWhitespaceAndComments();
            if (m_pos >= m_len) {
                break;
            }
            if (m_content[m_pos] == QLatin1Char(')')) {
                ++m_pos;
                break;
            }
            SExpr child;
            if (parseSExpr(child)) {
                out.listVal.append(std::move(child));
            }
        }
        return true;
    }

    if (c == QLatin1Char('"')) {
        ++m_pos;
        const int start = m_pos;
        while (m_pos < m_len && m_content[m_pos] != QLatin1Char('"')) {
            if (m_content[m_pos] == QLatin1Char('\\') && m_pos + 1 < m_len) {
                m_pos += 2;
            } else {
                ++m_pos;
            }
        }
        const QString text = m_content.mid(start, m_pos - start);
        if (m_pos < m_len && m_content[m_pos] == QLatin1Char('"')) {
            ++m_pos;
        }
        out.isList = false;
        out.listVal.clear();
        out.stringVal = QStringLiteral("\"%1\"").arg(text);
        return true;
    }

    const int start = m_pos;
    while (m_pos < m_len) {
        const QChar ch = m_content[m_pos];
        if (ch.isSpace() || ch == QLatin1Char('(') || ch == QLatin1Char(')')) {
            break;
        }
        if (ch == QLatin1Char(';') && m_pos + 1 < m_len && m_content[m_pos + 1] == QLatin1Char(';')) {
            break;
        }
        ++m_pos;
    }

    out.isList = false;
    out.listVal.clear();
    out.stringVal = m_content.mid(start, m_pos - start);
    return true;
}

QList<SExpr> SExprParser::parseAll() {
    QList<SExpr> exprs;
    while (true) {
        skipWhitespaceAndComments();
        if (m_pos >= m_len) {
            break;
        }
        SExpr expr;
        if (parseSExpr(expr)) {
            exprs.append(std::move(expr));
        }
    }
    return exprs;
}

KanataParser::KanataParser(QString filepath)
    : m_filepath(std::move(filepath)) {}

KanataConfig KanataParser::parse() {
    m_error.clear();
    QFile file(m_filepath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        m_error = QStringLiteral("Cannot read %1: %2")
                      .arg(m_filepath, file.errorString());
        return m_config;
    }

    const QString content = QString::fromUtf8(file.readAll());
    file.close();

    m_rawLines = content.split(QLatin1Char('\n'));
    extractLineComments();
    extractAliasComments();

    SExprParser sexprParser(content);
    const QList<SExpr> topExprs = sexprParser.parseAll();

    // Pass 1: includes, vars, aliases, platform, defsrc
    for (const SExpr &expr : topExprs) {
        if (!expr.isList || expr.listVal.isEmpty()) {
            continue;
        }
        const QString head = expr.listVal.first().stringVal;
        if (head == QStringLiteral("include")) {
            parseInclude(expr);
        } else if (head == QStringLiteral("defvar")) {
            parseDefvar(expr.listVal.mid(1));
        } else if (head == QStringLiteral("defalias")) {
            parseDefalias(expr.listVal.mid(1));
        } else if (head == QStringLiteral("platform")) {
            parsePlatform(expr.listVal.mid(1));
        } else if (head == QStringLiteral("defsrc")) {
            parseDefsrc(expr.listVal.mid(1));
        }
    }

    // Pass 2: deflayer, deflayermap
    for (const SExpr &expr : topExprs) {
        if (!expr.isList || expr.listVal.isEmpty()) {
            continue;
        }
        const QString head = expr.listVal.first().stringVal;
        if (head == QStringLiteral("deflayer")) {
            parseDeflayer(expr.listVal.mid(1));
        } else if (head == QStringLiteral("deflayermap")) {
            parseDeflayermap(expr.listVal.mid(1));
        }
    }

    // A file that parsed without a single deflayer is not a kanata config (a
    // truncated download, the wrong path, a syntax error): saying so is better
    // than rendering an empty keyboard.
    if (m_config.layers.isEmpty()) {
        m_error = QStringLiteral("No layers found in %1").arg(m_filepath);
    }

    return m_config;
}

void KanataParser::parseInclude(const SExpr &expr) {
    if (expr.listVal.size() < 2) {
        return;
    }
    QString incFile = expr.listVal[1].stringVal;
    if (incFile.startsWith(QLatin1Char('"')) && incFile.endsWith(QLatin1Char('"')) && incFile.length() >= 2) {
        incFile = incFile.mid(1, incFile.length() - 2);
    }
    const QString incPath = QFileInfo(m_filepath).dir().filePath(incFile);
    if (!QFileInfo::exists(incPath)) {
        return;
    }

    KanataParser subParser(incPath);
    const KanataConfig subCfg = subParser.parse();

    for (auto it = subCfg.vars.cbegin(); it != subCfg.vars.cend(); ++it) {
        m_config.vars.insert(it.key(), it.value());
    }
    for (auto it = subCfg.aliases.cbegin(); it != subCfg.aliases.cend(); ++it) {
        m_config.aliases.insert(it.key(), it.value());
    }
    for (auto it = subCfg.aliasComments.cbegin(); it != subCfg.aliasComments.cend(); ++it) {
        m_config.aliasComments.insert(it.key(), it.value());
    }
    for (auto it = subCfg.layers.cbegin(); it != subCfg.layers.cend(); ++it) {
        if (!m_config.layers.contains(it.key())) {
            m_config.layers.insert(it.key(), it.value());
        }
    }
}

void KanataParser::extractLineComments() {
    int defsrcStart = -1;
    for (int i = 0; i < m_rawLines.size(); ++i) {
        if (m_rawLines[i].trimmed().startsWith(QStringLiteral("(defsrc"))) {
            defsrcStart = i;
            break;
        }
    }

    if (defsrcStart == -1) {
        return;
    }

    int idx = 0;
    for (int i = defsrcStart + 1; i < m_rawLines.size(); ++i) {
        const QString line = m_rawLines[i].trimmed();
        if (line.startsWith(QLatin1Char(')'))) {
            break;
        }
        if (line.isEmpty()) {
            continue;
        }

        const int commentPos = line.indexOf(QStringLiteral(";;"));
        if (commentPos != -1) {
            const QString tokenPart = line.left(commentPos).trimmed();
            const QString commentPart = line.mid(commentPos + 2).trimmed();
            const QStringList tokens = tokenPart.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
            if (tokens.size() == 1 && !commentPart.isEmpty()) {
                m_config.defsrcComments.insert(idx, commentPart);
            }
            idx += tokens.size();
        } else {
            const QStringList tokens = line.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
            idx += tokens.size();
        }
    }
}

void KanataParser::extractAliasComments() {
    bool inAliasBlock = false;
    for (const QString &rawLine : m_rawLines) {
        const QString line = rawLine.trimmed();
        if (line.startsWith(QStringLiteral("(defalias"))) {
            inAliasBlock = true;
            continue;
        }
        if (inAliasBlock && line.startsWith(QLatin1Char(')'))) {
            inAliasBlock = false;
            continue;
        }
        if (inAliasBlock) {
            const int commentPos = line.indexOf(QStringLiteral(";;"));
            if (commentPos != -1) {
                const QString tokenPart = line.left(commentPos).trimmed();
                const QString commentPart = line.mid(commentPos + 2).trimmed();
                const QStringList tokens = tokenPart.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
                if (!tokens.isEmpty()) {
                    m_config.aliasComments.insert(tokens.first(), commentPart);
                }
            }
        }
    }
}

void KanataParser::parseDefvar(const QList<SExpr> &items) {
    int idx = 0;
    while (idx + 1 < items.size()) {
        QString varName = items[idx].stringVal;
        if (varName.startsWith(QLatin1Char('$'))) {
            varName.remove(0, 1);
        }
        const QString val = sexprToString(items[idx + 1]);
        m_config.vars.insert(varName, val);
        idx += 2;
    }
}

void KanataParser::parseDefalias(const QList<SExpr> &items) {
    int idx = 0;
    while (idx + 1 < items.size()) {
        const QString aliasName = items[idx].stringVal;
        QString val = sexprToString(items[idx + 1]);
        val = substituteVars(val);
        m_config.aliases.insert(aliasName, val);
        idx += 2;
    }
}

void KanataParser::parsePlatform(const QList<SExpr> &items) {
    if (items.size() < 2) {
        return;
    }
    QStringList platNames;
    if (items[0].isList) {
        for (const auto &p : items[0].listVal) {
            platNames.append(p.stringVal);
        }
    } else {
        platNames.append(items[0].stringVal);
    }

    const bool isLinux = platNames.contains(QStringLiteral("linux"));
    if (!isLinux) {
        return;
    }

    for (int i = 1; i < items.size(); ++i) {
        const auto &block = items[i];
        if (block.isList && !block.listVal.isEmpty() && block.listVal.first().stringVal == QStringLiteral("defalias")) {
            parseDefalias(block.listVal.mid(1));
        }
    }
}

void KanataParser::parseDefsrc(const QList<SExpr> &items) {
    QStringList defsrcKeys;
    for (const auto &it : items) {
        if (it.isList) {
            for (const auto &sub : it.listVal) {
                defsrcKeys.append(sexprToString(sub));
            }
        } else {
            defsrcKeys.append(it.stringVal);
        }
    }
    m_config.defsrc = defsrcKeys;
}

void KanataParser::parseDeflayer(const QList<SExpr> &items) {
    if (items.isEmpty()) {
        return;
    }
    const QString layerName = items[0].isList && !items[0].listVal.isEmpty()
                                  ? items[0].listVal.first().stringVal
                                  : items[0].stringVal;

    QStringList actions;
    for (int i = 1; i < items.size(); ++i) {
        actions.append(sexprToString(items[i]));
    }

    QList<KeyDefinition> layerKeys;
    layerKeys.reserve(m_config.defsrc.size());

    for (int i = 0; i < m_config.defsrc.size(); ++i) {
        const QString srcName = m_config.defsrc[i];
        const QString actionRaw = (i < actions.size()) ? actions[i] : QStringLiteral("_");
        const QString resolved = resolveAlias(actionRaw);
        const KeyCategory category = classifyAction(actionRaw, resolved);
        const QString comment = m_config.defsrcComments.value(i, QString());

        QString aliasComment;
        if (actionRaw.startsWith(QLatin1Char('@'))) {
            aliasComment = m_config.aliasComments.value(actionRaw.mid(1), QString());
        }

        layerKeys.append(KeyDefinition{
            i,
            srcName,
            actionRaw,
            resolved,
            category,
            comment,
            aliasComment,
            QString(),
            QString(),
            QStringLiteral("main"),
            0,
            0,
            1.0
        });
    }

    m_config.layers.insert(layerName, Layer{
        layerName,
        layerKeys,
        false,
        sexprToString(SExpr{true, QString(), items})
    });
}

void KanataParser::parseDeflayermap(const QList<SExpr> &items) {
    if (items.isEmpty()) {
        return;
    }
    const QString layerName = items[0].isList && !items[0].listVal.isEmpty()
                                  ? items[0].listVal.first().stringVal
                                  : items[0].stringVal;

    QMap<QString, QString> pairMap;
    QString defaultAction = QStringLiteral("_");

    int idx = 1;
    while (idx + 1 < items.size()) {
        const QString inKey = items[idx].stringVal;
        const QString act = sexprToString(items[idx + 1]);
        if (inKey == QStringLiteral("_") || inKey == QStringLiteral("__") || inKey == QStringLiteral("___")) {
            defaultAction = act;
        } else {
            pairMap.insert(inKey, act);
        }
        idx += 2;
    }

    QList<KeyDefinition> layerKeys;
    layerKeys.reserve(m_config.defsrc.size());

    for (int i = 0; i < m_config.defsrc.size(); ++i) {
        const QString srcName = m_config.defsrc[i];
        const QString actionRaw = pairMap.value(srcName, defaultAction);
        const QString resolved = resolveAlias(actionRaw);
        const KeyCategory category = classifyAction(actionRaw, resolved);
        const QString comment = m_config.defsrcComments.value(i, QString());

        QString aliasComment;
        if (actionRaw.startsWith(QLatin1Char('@'))) {
            aliasComment = m_config.aliasComments.value(actionRaw.mid(1), QString());
        }

        layerKeys.append(KeyDefinition{
            i,
            srcName,
            actionRaw,
            resolved,
            category,
            comment,
            aliasComment,
            QString(),
            QString(),
            QStringLiteral("main"),
            0,
            0,
            1.0
        });
    }

    m_config.layers.insert(layerName, Layer{
        layerName,
        layerKeys,
        true,
        sexprToString(SExpr{true, QString(), items})
    });
}

QString KanataParser::substituteVars(QString text) const {
    for (auto it = m_config.vars.cbegin(); it != m_config.vars.cend(); ++it) {
        const QString pattern = QStringLiteral("\\$%1\\b").arg(QRegularExpression::escape(it.key()));
        text.replace(QRegularExpression(pattern), it.value());
    }
    return text;
}

QString KanataParser::resolveAlias(const QString &action) const {
    const QString act = action.trimmed();
    if (act.startsWith(QLatin1Char('@'))) {
        const QString aliasName = act.mid(1);
        if (m_config.aliases.contains(aliasName)) {
            return QStringLiteral("%1 -> %2").arg(act, m_config.aliases.value(aliasName));
        }
    }
    return act;
}

