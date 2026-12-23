#pragma once

#include "models.h"
#include <QList>
#include <QString>

// S-expression parser for Kanata configuration files.

struct SExpr {
    bool isList = false;
    QString stringVal;
    QList<SExpr> listVal;
};

QString sexprToString(const SExpr &expr);
KeyCategory classifyAction(const QString &action, const QString &resolved);

class SExprParser {
public:
    explicit SExprParser(QString content);
    QList<SExpr> parseAll();

private:
    void skipWhitespaceAndComments();
    bool parseSExpr(SExpr &out);

    QString m_content;
    int m_pos = 0;
    int m_len = 0;
};

class KanataParser {
public:
    explicit KanataParser(QString filepath);
    KanataConfig parse();

    /// Empty when the last parse() read a usable config. Callers must check it:
    /// parse() returns an empty config both for a broken file and for an empty
    /// one, and an empty config would silently blank the viewer.
    QString error() const { return m_error; }

private:
    void extractLineComments();
    void extractAliasComments();
    void parseInclude(const SExpr &expr);
    void parseDefvar(const QList<SExpr> &items);
    void parseDefalias(const QList<SExpr> &items);
    void parsePlatform(const QList<SExpr> &items);
    void parseDefsrc(const QList<SExpr> &items);
    void parseDeflayer(const QList<SExpr> &items);
    void parseDeflayermap(const QList<SExpr> &items);

    QString substituteVars(QString text) const;
    QString resolveAlias(const QString &action) const;

    QString m_filepath;
    KanataConfig m_config;
    QStringList m_rawLines;
    QString m_error;
};
