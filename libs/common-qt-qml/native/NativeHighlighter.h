#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include <KSyntaxHighlighting/Repository>
#include <KSyntaxHighlighting/SyntaxHighlighter>

#include <common-qt/syntax_highlighter.h>

#include <QMetaObject>
#include <QPointer>
#include <QQuickTextDocument>
#include <QTextDocument>
#include <QVariantMap>

/// Adapts the Qt Quick TextEdit document to KSyntaxHighlighting.
///
/// The class itself is a QSyntaxHighlighter, so the QTextDocument remains
/// owned by Qt Quick. QML supplies the text role palette used by CommonUi.
class NativeHighlighter : public KSyntaxHighlighting::SyntaxHighlighter {
    Q_OBJECT
    QML_NAMED_ELEMENT(NativeHighlighter)
    Q_PROPERTY(QQuickTextDocument *textDocument READ textDocument WRITE setTextDocument NOTIFY textDocumentChanged)
    Q_PROPERTY(QString definition READ definitionName WRITE setDefinitionName NOTIFY definitionChanged)
    Q_PROPERTY(QString filePath READ filePath WRITE setFilePath NOTIFY filePathChanged)
    Q_PROPERTY(QString activeDefinition READ activeDefinition NOTIFY activeDefinitionChanged)
    Q_PROPERTY(QVariantMap palette READ palette WRITE setPalette NOTIFY paletteChanged)
    Q_PROPERTY(QString searchText READ searchText WRITE setSearchText NOTIFY searchTextChanged)
    Q_PROPERTY(QVariantList searchMatches READ searchMatches NOTIFY searchMatchesChanged)
    Q_PROPERTY(bool searchLimited READ searchLimited NOTIFY searchLimitedChanged)
    Q_PROPERTY(int currentSearchMatch READ currentSearchMatch WRITE setCurrentSearchMatch NOTIFY currentSearchMatchChanged)

public:
    static constexpr int kMaxHighlightedCharacters = CommonUi::SyntaxHighlighter::kMaxHighlightedCharacters;
    static constexpr int kMaxSearchableCharacters = 1000000;

    explicit NativeHighlighter(QObject *parent = nullptr);

    QQuickTextDocument *textDocument() const;
    void setTextDocument(QQuickTextDocument *document);

    QString definitionName() const;
    void setDefinitionName(const QString &name);
    QString filePath() const;
    void setFilePath(const QString &filePath);
    QString activeDefinition() const;

    QVariantMap palette() const;
    void setPalette(const QVariantMap &palette);
    QString searchText() const;
    void setSearchText(const QString &text);
    QVariantList searchMatches() const;
    bool searchLimited() const;
    int currentSearchMatch() const;
    void setCurrentSearchMatch(int index);

    Q_INVOKABLE QStringList availableDefinitions() const;

signals:
    void textDocumentChanged();
    void definitionChanged();
    void filePathChanged();
    void activeDefinitionChanged();
    void paletteChanged();
    void searchTextChanged();
    void searchMatchesChanged();
    void searchLimitedChanged();
    void currentSearchMatchChanged();

protected:
    void highlightBlock(const QString &text) override;
    void applyFormat(int offset, int length, const KSyntaxHighlighting::Format &format) override;

private:
    void refreshUnderlyingDocument();
    void refreshDefinition();
    void refreshSearchMatches();
    void applySearchFormats(const QString &text);
    QColor colorForFormat(const KSyntaxHighlighting::Format &format) const;
    QColor paletteColor(const QString &name) const;

    KSyntaxHighlighting::Repository m_repository;
    QPointer<QQuickTextDocument> m_quickDocument;
    QPointer<QTextDocument> m_document;
    QString m_definitionName;
    QString m_filePath;
    QString m_activeDefinitionName;
    QVariantMap m_palette;
    QString m_searchText;
    QVariantList m_searchMatches;
    bool m_searchLimited = false;
    int m_currentSearchMatch = -1;
    QMetaObject::Connection m_quickDocumentDestroyedConnection;
    QMetaObject::Connection m_quickDocumentChangedConnection;
    QMetaObject::Connection m_documentContentsChangedConnection;
    QMetaObject::Connection m_documentDestroyedConnection;
};
