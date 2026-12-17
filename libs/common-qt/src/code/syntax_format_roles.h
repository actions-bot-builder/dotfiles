#pragma once

#include <common-qt/theme.h>

#include <KSyntaxHighlighting/Format>
#include <KSyntaxHighlighting/Repository>
#include <KSyntaxHighlighting/Theme>

#include <QColor>
#include <QFont>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QMimeDatabase>
#include <QRegularExpression>
#include <QTextCharFormat>

namespace CommonUi::Internal {

/// Shared token-to-theme-role mapping for the Widgets and Qt Quick editors.
inline ColorRole syntaxTextColorRole(const KSyntaxHighlighting::Format &format) {
  using TextStyle = KSyntaxHighlighting::Theme::TextStyle;

  const QString name = format.name();
  if (name == QStringLiteral("Added line") || name == QStringLiteral("Changed line (new)")) {
    return ColorRole::SuccessText;
  }
  if (name == QStringLiteral("Removed line") || name == QStringLiteral("Changed line (old)")) {
    return ColorRole::ErrorText;
  }

  switch (format.textStyle()) {
  case TextStyle::Keyword:
  case TextStyle::ControlFlow:
  case TextStyle::Import:
  case TextStyle::Preprocessor:
  case TextStyle::Annotation:
    return ColorRole::Violet;
  case TextStyle::Function:
  case TextStyle::Extension:
    return ColorRole::Accent;
  case TextStyle::Variable:
  case TextStyle::BuiltIn:
  case TextStyle::SpecialString:
  case TextStyle::DecVal:
  case TextStyle::BaseN:
  case TextStyle::Float:
  case TextStyle::Constant:
    return ColorRole::Orange;
  case TextStyle::Operator:
  case TextStyle::SpecialChar:
  case TextStyle::Information:
    return ColorRole::Info;
  case TextStyle::Attribute:
  case TextStyle::DataType:
  case TextStyle::CommentVar:
  case TextStyle::Warning:
    return ColorRole::Warning;
  case TextStyle::Char:
  case TextStyle::String:
  case TextStyle::VerbatimString:
    return ColorRole::SuccessText;
  case TextStyle::Comment:
  case TextStyle::Documentation:
  case TextStyle::RegionMarker:
    return ColorRole::SecondaryText;
  case TextStyle::Alert:
  case TextStyle::Error:
    return ColorRole::ErrorText;
  case TextStyle::Normal:
  case TextStyle::Others:
    break;
  }
  return ColorRole::PrimaryText;
}

/// Keeps language auto-detection identical in the Widgets and Qt Quick editors.
inline KSyntaxHighlighting::Definition detectSyntaxDefinition(
    const KSyntaxHighlighting::Repository &repository, const QString &text) {
  const QString trimmed = text.trimmed();
  if (trimmed.isEmpty()) {
    return {};
  }

  if (trimmed.startsWith(QStringLiteral("#!"))) {
    const QString firstLine = trimmed.section('\n', 0, 0).toLower();
    if (firstLine.contains(QStringLiteral("python"))) {
      return repository.definitionForName(QStringLiteral("Python"));
    }
    if (firstLine.contains(QStringLiteral("node"))) {
      return repository.definitionForName(QStringLiteral("JavaScript"));
    }
    if (firstLine.contains(QStringLiteral("sh")) || firstLine.contains(QStringLiteral("bash"))) {
      return repository.definitionForName(QStringLiteral("Bash"));
    }
  }

  QJsonParseError parseError;
  const QJsonDocument json = QJsonDocument::fromJson(text.toUtf8(), &parseError);
  if (parseError.error == QJsonParseError::NoError && !json.isNull()) {
    return repository.definitionForName(QStringLiteral("JSON"));
  }

  const QString mimeType = QMimeDatabase().mimeTypeForData(text.toUtf8()).name();
  if (mimeType != QStringLiteral("text/plain")) {
    const auto definition = repository.definitionForMimeType(mimeType);
    if (definition.isValid()) {
      return definition;
    }
  }

  if (QRegularExpression(R"((^|\n)\s*(async\s+)?(def|class)\s+[A-Za-z_])")
          .match(text).hasMatch() ||
      QRegularExpression(R"((^|\n)\s*if\s+__name__\s*==)").match(text).hasMatch()) {
    return repository.definitionForName(QStringLiteral("Python"));
  }
  if (QRegularExpression(R"((^|\n)\s*#include\s*[<"])").match(text).hasMatch() ||
      text.contains(QStringLiteral("std::")) ||
      QRegularExpression(R"((^|\n)\s*(int|void)\s+main\s*\()")
          .match(text).hasMatch()) {
    return repository.definitionForName(QStringLiteral("C++"));
  }
  if (QRegularExpression(R"((^|\n)\s*(export\s+[A-Za-z_]+=|set\s+-[euxo]|if\s+\[\[|fi\s*$))")
          .match(text).hasMatch()) {
    return repository.definitionForName(QStringLiteral("Bash"));
  }
  if (trimmed.startsWith(QStringLiteral("---\n")) ||
      QRegularExpression(R"((^|\n)[A-Za-z_][\w.-]*:\s+\S+.*\n[A-Za-z_][\w.-]*:\s+\S+)")
          .match(text).hasMatch()) {
    return repository.definitionForName(QStringLiteral("YAML"));
  }

  return {};
}

/// Constructs the character format shared by both editor implementations.
inline QTextCharFormat syntaxCharacterFormat(const KSyntaxHighlighting::Format &format,
                                            const KSyntaxHighlighting::Theme &theme,
                                            const QColor &foreground) {
  QTextCharFormat styled;
  styled.setForeground(foreground);
  if (format.hasBackgroundColor(theme)) {
    styled.setBackground(format.backgroundColor(theme));
  }
  if (format.isBold(theme)) {
    styled.setFontWeight(QFont::Bold);
  } else if (format.textStyle() == KSyntaxHighlighting::Theme::Normal) {
    styled.setFontWeight(QFont::Medium);
  } else {
    styled.setFontWeight(QFont::Bold);
  }
  if (format.isItalic(theme)) {
    styled.setFontItalic(true);
  }
  if (format.isUnderline(theme)) {
    styled.setFontUnderline(true);
  }
  if (format.isStrikeThrough(theme)) {
    styled.setFontStrikeOut(true);
  }
  return styled;
}

} // namespace CommonUi::Internal
