#pragma once

#include <KSyntaxHighlighting/Definition>
#include <KSyntaxHighlighting/Format>
#include <KSyntaxHighlighting/Repository>
#include <KSyntaxHighlighting/SyntaxHighlighter>

#include <QFont>
#include <QString>

class QTextDocument;

namespace CommonUi {

/// Wrapper over KSyntaxHighlighting that owns its Repository and picks a definition.
class SyntaxHighlighter : public KSyntaxHighlighting::SyntaxHighlighter {
public:
  /// Non-empty `definitionName` pins a definition (e.g. "Markdown"); otherwise auto-detect.
  explicit SyntaxHighlighter(QTextDocument *document, const QString &definitionName = QString());

  /// Switches to named definition; unknown name clears highlighting.
  void setDefinitionName(const QString &name);

  /// Applies `text` and auto-detects language. Oversized blobs unhighlighted.
  void setText(const QString &text);

  /// Picks the definition for `filePath` (its name and extension), falling back
  /// to auto-detection from `text` when the repository has none for that name.
  /// This is what an editor of a real file wants: a C++ buffer named `foo.txt`
  /// is highlighted as C++, not guessed from its contents.
  bool setDefinitionForFile(const QString &filePath, const QString &text);

  /// Tries shebang, JSON, MIME type, then regex heuristics. Invalid if nothing matches.
  KSyntaxHighlighting::Definition detectDefinition(const QString &text) const;

  KSyntaxHighlighting::Repository &repository() { return m_repository; }

  static constexpr int kMaxHighlightedCharacters = 100000;
  static constexpr int kHighlightedFontWeight = QFont::Bold;

protected:
  /// Renders tokens with Material palette (WCAG AA contrast) and bold weight.
  void applyFormat(int offset, int length, const KSyntaxHighlighting::Format &format) override;

private:
  KSyntaxHighlighting::Repository m_repository;
  QString m_pinnedDefinitionName;
};

}
