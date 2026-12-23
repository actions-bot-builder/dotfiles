#include "config.h"

#include <common-qt/json_store.h>

#include <common-qt/prelude.h>
#include <cstdlib>
#include <iostream>

namespace {

/// A bare word boundary: `yekker` or `yek.sh` is a different program.
bool startsWithYekWord(const QString &value) {
    return value.startsWith(QStringLiteral("yek")) &&
           (value.size() == 3 || value.at(3).isSpace());
}

struct YekScript {
    /// Wrapper before the script (`bash -c '`), empty for a bare command.
    QString prefix;
    /// The shell script that starts with yek.
    QString script;
    /// Closing quote of the wrapper, empty for a bare command.
    QString suffix;
};

/// The yek menu entries are written as `bash -c 'yek … | wl-copy'`, so the
/// program is not the first word of the stored command. Accept both that
/// wrapper and a bare `yek …` command.
std::optional<YekScript> splitYekScript(const QString &command) {
    const QString trimmed = command.trimmed();
    if (startsWithYekWord(trimmed)) {
        return YekScript{QString(), trimmed, QString()};
    }

    static const QRegularExpression wrapper(
        QStringLiteral(R"(^((?:bash|sh|zsh)\s+-c\s+)(['\"])([\s\S]*)\2$)"));
    const QRegularExpressionMatch match = wrapper.match(trimmed);
    if (!match.hasMatch()) {
        return std::nullopt;
    }
    const QString script = match.captured(3).trimmed();
    if (!startsWithYekWord(script)) {
        return std::nullopt;
    }
    return YekScript{match.captured(1) + match.captured(2), script, match.captured(2)};
}

/// Offset just past yek's arguments: the first pipe outside single/double
/// quotes and escapes (`… | wl-copy`), or the end of the script.
int endOfYekInvocation(const QString &script) {
    bool singleQuoted = false;
    bool doubleQuoted = false;
    bool escaped = false;
    for (int i = 0; i < script.size(); ++i) {
        const QChar character = script.at(i);
        if (escaped) {
            escaped = false;
            continue;
        }
        if (character == QLatin1Char('\\') && !singleQuoted) {
            escaped = true;
            continue;
        }
        if (character == QLatin1Char('\'') && !doubleQuoted) {
            singleQuoted = !singleQuoted;
            continue;
        }
        if (character == QLatin1Char('"') && !singleQuoted) {
            doubleQuoted = !doubleQuoted;
            continue;
        }
        if (character == QLatin1Char('|') && !singleQuoted && !doubleQuoted) {
            return i;
        }
    }
    return script.size();
}

QString appendYekFlag(const QString &command, const QString &flag) {
    const std::optional<YekScript> parts = splitYekScript(command);
    if (!parts.has_value()) {
        return command;
    }

    QString script = parts->script;
    const int pipeAt = endOfYekInvocation(script);
    int insertAt = pipeAt;
    while (insertAt > 0 && script.at(insertAt - 1).isSpace()) {
        --insertAt;
    }
    // Keep exactly one separator before the pipe, so adding the flag never
    // leaves `--peek  | wl-copy` behind.
    if (pipeAt > insertAt) {
        script.replace(insertAt, pipeAt - insertAt, QStringLiteral(" "));
    }
    script.insert(insertAt, flag);
    return parts->prefix + script + parts->suffix;
}

} // namespace

bool isYekCommand(const QString &command) { return splitYekScript(command).has_value(); }

QString peekCommand(const QString &command) {
    return appendYekFlag(command, QStringLiteral(" --peek"));
}

QString noTestsCommand(const QString &command) {
    return appendYekFlag(
        command,
        QStringLiteral(
            " --ignore-patterns \"tests/**\" \"**/tests/**\" \"test/**\" \"**/test/**\" "
            "\"__tests__/**\" \"**/__tests__/**\" \"*_test.*\" \"**/*_test.*\" \"*.test.*\" "
            "\"**/*.test.*\" \"test_*\" \"**/test_*\""));
}

QString Config::getConfigPath() {
    return CommonUi::JsonStore::configPath(QStringLiteral("pie_menu"),
                                           QStringLiteral("config.json"));
}

Config Config::loadConfig() {
    QString error;
    Config config = loadFrom(getConfigPath(), &error);
    if (!error.isEmpty()) {
        std::cerr << error.toStdString() << "\n";
        std::exit(1);
    }
    return config;
}

Config Config::loadConfigOpt(bool *ok) {
    QString error;
    Config config = loadFrom(getConfigPath(), &error);
    if (ok) *ok = error.isEmpty();
    return config;
}

bool Config::saveConfig(const Config &config, QString *error) {
    const QString path = getConfigPath();
    const bool saved = CommonUi::JsonStore::saveShared(
        path, CommonUi::JsonMapping::toObject(config, Config::jsonFields()),
        Config::kDataRevision);
    if (!saved) {
        if (error) {
            *error = QStringLiteral("Failed to write configuration to %1").arg(path);
        }
        return false;
    }
    return true;
}

QString Config::expandVars(const QString &text, const QHash<QString, QString> &vars) {
    QString result = text;

    static const QRegularExpression varRegex(
        QStringLiteral(R"(\$\{([a-zA-Z_][a-zA-Z0-9_]*)\}|\$([a-zA-Z_][a-zA-Z0-9_]*))"));

    int offset = 0;
    QRegularExpressionMatch match = varRegex.match(result, offset);
    while (match.hasMatch()) {
        const QString varName = match.captured(1).isEmpty() ? match.captured(2) : match.captured(1);
        QString replacement;
        if (vars.contains(varName)) {
            replacement = vars.value(varName);
        } else {
            replacement = qEnvironmentVariable(varName.toUtf8().constData());
        }

        result.replace(match.capturedStart(), match.capturedLength(), replacement);
        offset = match.capturedStart() + replacement.length();
        match = varRegex.match(result, offset);
    }

    if (result.startsWith(QLatin1Char('~'))) {
        result = QDir::homePath() + result.mid(1);
    }

    return result;
}
