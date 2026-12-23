#include "NativeHighlighter.h"

#include "syntax_format_roles.h"

#include <KSyntaxHighlighting/Format>
#include <KSyntaxHighlighting/Theme>

#include <QFileInfo>

namespace {

constexpr int kMaxSearchMatches = 5000;

QString paletteName(CommonUi::ColorRole role) {
    using CommonUi::ColorRole;
    switch (role) {
    case ColorRole::SuccessText:
        return QStringLiteral("successText");
    case ColorRole::ErrorText:
        return QStringLiteral("errorText");
    case ColorRole::Violet:
        return QStringLiteral("violet");
    case ColorRole::Accent:
        return QStringLiteral("accent");
    case ColorRole::Orange:
        return QStringLiteral("orange");
    case ColorRole::Info:
        return QStringLiteral("info");
    case ColorRole::Warning:
        return QStringLiteral("warning");
    case ColorRole::SecondaryText:
        return QStringLiteral("secondaryText");
    case ColorRole::PrimaryText:
    default:
        return QStringLiteral("primaryText");
    }
}

} // namespace

NativeHighlighter::NativeHighlighter(QObject *parent)
    : KSyntaxHighlighting::SyntaxHighlighter(parent) {
    setTheme(m_repository.defaultTheme(KSyntaxHighlighting::Repository::DarkTheme));
}

QQuickTextDocument *NativeHighlighter::textDocument() const {
    return m_quickDocument.data();
}

void NativeHighlighter::setTextDocument(QQuickTextDocument *document) {
    if (m_quickDocument == document) {
        refreshUnderlyingDocument();
        return;
    }

    QObject::disconnect(m_quickDocumentDestroyedConnection);
    QObject::disconnect(m_quickDocumentChangedConnection);
    m_quickDocument = document;

    if (document) {
        m_quickDocumentDestroyedConnection = connect(document, &QObject::destroyed, this, [this] {
            m_quickDocument.clear();
            refreshUnderlyingDocument();
            emit textDocumentChanged();
        });
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
        m_quickDocumentChangedConnection = connect(
            document, &QQuickTextDocument::textDocumentChanged, this,
            &NativeHighlighter::refreshUnderlyingDocument);
#endif
    }

    refreshUnderlyingDocument();
    emit textDocumentChanged();
}

QString NativeHighlighter::definitionName() const {
    return m_definitionName;
}

void NativeHighlighter::setDefinitionName(const QString &name) {
    if (m_definitionName == name) {
        return;
    }
    m_definitionName = name;
    refreshDefinition();
    emit definitionChanged();
}

QString NativeHighlighter::filePath() const {
    return m_filePath;
}

void NativeHighlighter::setFilePath(const QString &filePath) {
    if (m_filePath == filePath) {
        return;
    }
    m_filePath = filePath;
    refreshDefinition();
    emit filePathChanged();
}

QString NativeHighlighter::activeDefinition() const {
    return m_activeDefinitionName;
}

QVariantMap NativeHighlighter::palette() const {
    return m_palette;
}

void NativeHighlighter::setPalette(const QVariantMap &palette) {
    if (m_palette == palette) {
        return;
    }
    m_palette = palette;
    rehighlight();
    emit paletteChanged();
}

QString NativeHighlighter::searchText() const {
    return m_searchText;
}

void NativeHighlighter::setSearchText(const QString &text) {
    if (m_searchText == text) {
        return;
    }
    m_searchText = text;
    refreshSearchMatches();
    emit searchTextChanged();
}

QVariantList NativeHighlighter::searchMatches() const {
    return m_searchMatches;
}

bool NativeHighlighter::searchLimited() const {
    return m_searchLimited;
}

int NativeHighlighter::currentSearchMatch() const {
    return m_currentSearchMatch;
}

void NativeHighlighter::setCurrentSearchMatch(int index) {
    if (index < -1 || index >= m_searchMatches.size()) {
        index = -1;
    }
    if (m_currentSearchMatch == index) {
        return;
    }
    m_currentSearchMatch = index;
    rehighlight();
    emit currentSearchMatchChanged();
}

QStringList NativeHighlighter::availableDefinitions() const {
    QStringList names;
    const auto definitions = m_repository.definitions();
    names.reserve(static_cast<qsizetype>(definitions.size()));
    for (const auto &definition : definitions) {
        names.append(definition.name());
    }
    return names;
}

void NativeHighlighter::refreshUnderlyingDocument() {
    QTextDocument *document = m_quickDocument ? m_quickDocument->textDocument() : nullptr;
    if (m_document == document && QSyntaxHighlighter::document() == document) {
        refreshDefinition();
        refreshSearchMatches();
        return;
    }

    QObject::disconnect(m_documentContentsChangedConnection);
    QObject::disconnect(m_documentDestroyedConnection);
    m_document = document;
    QSyntaxHighlighter::setDocument(document);

    if (document) {
        m_documentContentsChangedConnection = connect(
            document, &QTextDocument::contentsChanged, this, [this] {
                refreshDefinition();
                refreshSearchMatches();
            });
        m_documentDestroyedConnection = connect(document, &QObject::destroyed, this, [this] {
            m_document.clear();
            QSyntaxHighlighter::setDocument(nullptr);
            refreshDefinition();
            refreshSearchMatches();
        });
    }
    refreshDefinition();
    refreshSearchMatches();
}

void NativeHighlighter::refreshDefinition() {
    KSyntaxHighlighting::Definition next;
    QTextDocument *document = m_document.data();
    const int characterCount = document ? qMax(0, document->characterCount() - 1) : 0;
    if (document && characterCount <= kMaxHighlightedCharacters) {
        if (m_definitionName.isEmpty()) {
            if (!m_filePath.isEmpty()) {
                next = m_repository.definitionForFileName(QFileInfo(m_filePath).fileName());
            }
            if (!next.isValid()) {
                next = CommonUi::Internal::detectSyntaxDefinition(m_repository, document->toPlainText());
            }
        } else {
            next = m_repository.definitionForName(m_definitionName);
        }
    }

    const QString nextName = next.isValid() ? next.name() : QString();
    const bool definitionChanged = m_activeDefinitionName != nextName;
    if (definitionChanged || KSyntaxHighlighting::AbstractHighlighter::definition().isValid() != next.isValid()) {
        KSyntaxHighlighting::SyntaxHighlighter::setDefinition(next);
        m_activeDefinitionName = nextName;
        emit activeDefinitionChanged();
    }
}

void NativeHighlighter::refreshSearchMatches() {
    QVariantList matches;
    QTextDocument *document = m_document.data();
    const int characterCount = document ? qMax(0, document->characterCount() - 1) : 0;
    const bool limited = document && !m_searchText.isEmpty()
                         && characterCount > kMaxSearchableCharacters;
    if (m_searchLimited != limited) {
        m_searchLimited = limited;
        emit searchLimitedChanged();
    }
    if (document && !m_searchText.isEmpty() && !limited) {
        QTextCursor cursor(document);
        cursor.movePosition(QTextCursor::Start);
        while (matches.size() < kMaxSearchMatches) {
            cursor = document->find(m_searchText, cursor);
            if (cursor.isNull() || !cursor.hasSelection()) {
                break;
            }
            matches.append(QVariantMap{
                {QStringLiteral("start"), cursor.selectionStart()},
                {QStringLiteral("length"), cursor.selectionEnd() - cursor.selectionStart()},
            });
            cursor.setPosition(cursor.selectionEnd());
        }
    }

    if (m_searchMatches == matches) {
        return;
    }
    m_searchMatches = matches;
    if (m_searchMatches.isEmpty()) {
        if (m_currentSearchMatch != -1) {
            m_currentSearchMatch = -1;
            emit currentSearchMatchChanged();
        }
    } else if (m_currentSearchMatch >= m_searchMatches.size()) {
        m_currentSearchMatch = m_searchMatches.size() - 1;
        emit currentSearchMatchChanged();
    }
    rehighlight();
    emit searchMatchesChanged();
}

QColor NativeHighlighter::paletteColor(const QString &name) const {
    const QVariant value = m_palette.value(name);
    if (value.canConvert<QColor>()) {
        const QColor color = value.value<QColor>();
        if (color.isValid()) {
            return color;
        }
    }
    return QColor(value.toString());
}

QColor NativeHighlighter::colorForFormat(const KSyntaxHighlighting::Format &format) const {
    const CommonUi::ColorRole role = CommonUi::Internal::syntaxTextColorRole(format);
    const QColor color = paletteColor(paletteName(role));
    return color.isValid() ? color : format.textColor(theme());
}

void NativeHighlighter::highlightBlock(const QString &text) {
    if (m_document && m_document->characterCount() - 1 > kMaxHighlightedCharacters) {
        setCurrentBlockState(0);
        applySearchFormats(text);
        return;
    }
    KSyntaxHighlighting::SyntaxHighlighter::highlightBlock(text);
    applySearchFormats(text);
}

void NativeHighlighter::applySearchFormats(const QString &text) {
    if (text.isEmpty() || m_searchMatches.isEmpty()) {
        return;
    }

    const int blockStart = currentBlock().position();
    const int blockEnd = blockStart + text.size();
    for (int i = 0; i < m_searchMatches.size(); ++i) {
        const QVariantMap match = m_searchMatches.at(i).toMap();
        const int matchStart = match.value(QStringLiteral("start")).toInt();
        const int matchEnd = matchStart + match.value(QStringLiteral("length")).toInt();
        const int start = qMax(blockStart, matchStart);
        const int end = qMin(blockEnd, matchEnd);
        if (start >= end) {
            continue;
        }

        const bool currentMatch = i == m_currentSearchMatch;
        auto decorate = [this, currentMatch](QTextCharFormat format) {
            if (currentMatch) {
                const QColor current = paletteColor(QStringLiteral("accent"));
                if (current.isValid()) {
                    format.setBackground(current);
                }
                const QColor warning = paletteColor(QStringLiteral("warning"));
                format.setUnderlineStyle(QTextCharFormat::SingleUnderline);
                if (warning.isValid()) {
                    format.setUnderlineColor(warning);
                }
            } else {
                QColor background = paletteColor(QStringLiteral("selection"));
                if (background.isValid()) {
                    background.setAlpha(110);
                    format.setBackground(background);
                }
            }
            return format;
        };

        // QSyntaxHighlighter::setFormat replaces the format for a range rather
        // than merging it. Start from the syntax format and split the search
        // range where the syntax format changes so search backgrounds retain
        // each character's foreground, weight, and style.
        int runStart = start;
        QTextCharFormat runFormat = QSyntaxHighlighter::format(runStart - blockStart);
        for (int position = runStart + 1; position < end; ++position) {
            const QTextCharFormat nextFormat = QSyntaxHighlighter::format(position - blockStart);
            if (nextFormat == runFormat) {
                continue;
            }
            setFormat(runStart - blockStart, position - runStart, decorate(runFormat));
            runStart = position;
            runFormat = nextFormat;
        }
        setFormat(runStart - blockStart, end - runStart, decorate(runFormat));
    }
}

void NativeHighlighter::applyFormat(int offset, int length,
                                    const KSyntaxHighlighting::Format &format) {
    if (length == 0) {
        return;
    }

    QSyntaxHighlighter::setFormat(
        offset, length,
        CommonUi::Internal::syntaxCharacterFormat(format, theme(), colorForFormat(format)));
}
