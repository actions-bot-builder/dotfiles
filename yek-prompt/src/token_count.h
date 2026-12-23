#pragma once

#include <QRegularExpression>
#include <QString>

// Token counting helpers for prompt text.

namespace TokenCount {

/// Returns the Gemini token count in token_counter.py output, or -1 if absent.
inline int parseGeminiTokens(const QString &output) {
  static const QRegularExpression re(QStringLiteral(R"(Gemini tokens:\s*(\d+))"));
  const auto match = re.match(output);
  return match.hasMatch() ? match.captured(1).toInt() : -1;
}

} // namespace TokenCount
