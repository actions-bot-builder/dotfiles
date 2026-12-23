#include "common-qt/syntax_highlighter.h"

#include "common-qt/theme.h"
#include "syntax_format_roles.h"

#include <common-qt/widgets.h>

namespace {

using CommonUi::themeColor;

QColor syntaxTextColor(const KSyntaxHighlighting::Format &format) {
  return themeColor(CommonUi::Internal::syntaxTextColorRole(format));
}

}
namespace CommonUi {

SyntaxHighlighter::SyntaxHighlighter(QTextDocument *document, const QString &definitionName)
    : KSyntaxHighlighting::SyntaxHighlighter(document) {
  setTheme(m_repository.defaultTheme(KSyntaxHighlighting::Repository::DarkTheme));
  if (!definitionName.isEmpty()) {
    setDefinitionName(definitionName);
  }
}

void SyntaxHighlighter::applyFormat(int offset, int length,
                                    const KSyntaxHighlighting::Format &format) {
  if (length == 0) {
    return;
  }
  QSyntaxHighlighter::setFormat(
      offset, length,
      CommonUi::Internal::syntaxCharacterFormat(format, theme(), syntaxTextColor(format)));
}

void SyntaxHighlighter::setDefinitionName(const QString &name) {
  m_pinnedDefinitionName = name;
  setDefinition(m_repository.definitionForName(name));
}

bool SyntaxHighlighter::setDefinitionForFile(const QString &filePath, const QString &text) {
  if (text.size() > kMaxHighlightedCharacters) {
    setDefinition(KSyntaxHighlighting::Definition());
    return false;
  }

  const auto definition = m_repository.definitionForFileName(QFileInfo(filePath).fileName());
  if (definition.isValid()) {
    m_pinnedDefinitionName = definition.name();
    setDefinition(definition);
    rehighlight();
    return true;
  }

  // No definition for this name: let the content decide, which means dropping
  // any definition a previous file pinned.
  m_pinnedDefinitionName.clear();
  setText(text);
  return false;
}

void SyntaxHighlighter::setText(const QString &text) {
  if (text.size() > kMaxHighlightedCharacters) {
    setDefinition(KSyntaxHighlighting::Definition());
    return;
  }
  // Pinned definitions (e.g. Markdown) beat content sniffing.
  if (m_pinnedDefinitionName.isEmpty()) {
    setDefinition(detectDefinition(text));
  }
}

KSyntaxHighlighting::Definition SyntaxHighlighter::detectDefinition(const QString &text) const {
  return CommonUi::Internal::detectSyntaxDefinition(m_repository, text);
}

}
