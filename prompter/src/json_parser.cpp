#include "json_parser.h"

#include <QJsonDocument>
#include <QJsonParseError>

namespace Prompter {
namespace {

QString extractCandidate(const QString &raw, QStringList *notices) {
  QString text = raw;
  if (!text.isEmpty() && text.front() == QChar(0xFEFF)) {
    text.remove(0, 1);
  }
  text = text.trimmed();

  if (text.startsWith(QStringLiteral("```"))) {
    const qsizetype firstNewline = text.indexOf(QLatin1Char('\n'));
    if (firstNewline >= 0) {
      const QString body = text.mid(firstNewline + 1);
      const qsizetype closing = body.lastIndexOf(QStringLiteral("\n```"));
      if (closing >= 0) {
        text = body.left(closing).trimmed();
        notices->append(QStringLiteral("Removed surrounding Markdown code fences."));
      }
    }
  }

  QJsonParseError error;
  QJsonDocument::fromJson(text.toUtf8(), &error);
  if (error.error == QJsonParseError::NoError) {
    return text;
  }

  int start = -1;
  int depth = 0;
  bool inString = false;
  bool escaped = false;
  for (qsizetype index = 0; index < text.size(); ++index) {
    const QChar character = text.at(index);
    if (inString) {
      if (escaped) {
        escaped = false;
      } else if (character == QLatin1Char('\\')) {
        escaped = true;
      } else if (character == QLatin1Char('"')) {
        inString = false;
      }
      continue;
    }
    if (character == QLatin1Char('"')) {
      inString = true;
    } else if (character == QLatin1Char('{')) {
      if (depth == 0) {
        start = index;
      }
      ++depth;
    } else if (character == QLatin1Char('}') && depth > 0) {
      --depth;
      if (depth == 0 && start >= 0) {
        notices->append(
            QStringLiteral("Extracted the first JSON object and ignored surrounding text."));
        return text.mid(start, index - start + 1).trimmed();
      }
    }
  }
  return text;
}

QString repairLexically(const QString &text, QStringList *repairs) {
  QString output;
  output.reserve(text.size() + 64);
  bool inString = false;
  bool invalidEscape = false;
  bool controlCharacter = false;
  bool trailingComma = false;

  for (qsizetype index = 0; index < text.size(); ++index) {
    const QChar character = text.at(index);
    if (inString) {
      if (character == QLatin1Char('\\')) {
        if (index + 1 >= text.size()) {
          output.append(character);
          continue;
        }
        const QChar next = text.at(index + 1);
        if (QStringLiteral("\"\\/bfnrt").contains(next)) {
          output.append(character).append(next);
          ++index;
          continue;
        }
        if (next == QLatin1Char('u') && index + 5 < text.size()) {
          const QString digits = text.mid(index + 2, 4);
          bool valid = true;
          for (const QChar digit : digits) {
            if (!QStringLiteral("0123456789abcdefABCDEF").contains(digit)) {
              valid = false;
              break;
            }
          }
          if (valid) {
            output.append(text.mid(index, 6));
            index += 5;
            continue;
          }
        }
        output.append(QStringLiteral("\\\\"));
        invalidEscape = true;
        continue;
      }
      if (character == QLatin1Char('"')) {
        inString = false;
        output.append(character);
        continue;
      }
      if (character.unicode() < 0x20) {
        switch (character.unicode()) {
        case '\n':
          output.append(QStringLiteral("\\n"));
          break;
        case '\r':
          output.append(QStringLiteral("\\r"));
          break;
        case '\t':
          output.append(QStringLiteral("\\t"));
          break;
        default:
          output.append(QStringLiteral("\\u%1").arg(
              static_cast<uint>(character.unicode()), 4, 16, QLatin1Char('0')));
          break;
        }
        controlCharacter = true;
        continue;
      }
      output.append(character);
      continue;
    }

    if (character == QLatin1Char('"')) {
      inString = true;
      output.append(character);
      continue;
    }
    if (character == QLatin1Char(',')) {
      qsizetype lookahead = index + 1;
      while (lookahead < text.size() && text.at(lookahead).isSpace()) {
        ++lookahead;
      }
      if (lookahead < text.size() &&
          (text.at(lookahead) == QLatin1Char('}') ||
           text.at(lookahead) == QLatin1Char(']'))) {
        trailingComma = true;
        continue;
      }
    }
    output.append(character);
  }

  if (invalidEscape) {
    repairs->append(QStringLiteral("Escaped an invalid backslash escape inside a JSON string."));
  }
  if (controlCharacter) {
    repairs->append(QStringLiteral("Escaped a raw control character inside a JSON string."));
  }
  if (trailingComma) {
    repairs->append(QStringLiteral("Removed a trailing comma outside a JSON string."));
  }
  return output;
}

void fillLocation(const QString &text, qsizetype byteOffset, int *line,
                  int *column) {
  const QByteArray bytes = text.toUtf8();
  const qsizetype offset = qBound<qsizetype>(0, byteOffset, bytes.size());
  const QByteArray prefix = bytes.left(offset);
  *line = static_cast<int>(prefix.count('\n')) + 1;
  const qsizetype lastNewline = prefix.lastIndexOf('\n');
  *column = static_cast<int>(offset - lastNewline);
}

} // namespace

ParseOutcome parseJsonWithRepairs(const QString &raw) {
  ParseOutcome outcome;
  QString candidate =
      extractCandidate(QString(raw).replace(QStringLiteral("\r\n"), QStringLiteral("\n"))
                           .replace(QLatin1Char('\r'), QLatin1Char('\n')),
                       &outcome.repairs);
  candidate = candidate.trimmed();

  QJsonParseError firstError;
  QJsonDocument document = QJsonDocument::fromJson(candidate.toUtf8(), &firstError);
  if (firstError.error == QJsonParseError::NoError) {
    if (!document.isObject()) {
      outcome.error = QStringLiteral("The top-level JSON value must be an object.");
      return outcome;
    }
    outcome.plan = document.object();
    outcome.normalizedText = prettyJson(outcome.plan);
    return outcome;
  }

  QStringList lexicalRepairs;
  const QString repaired = repairLexically(candidate, &lexicalRepairs);
  QJsonParseError repairedError;
  document = QJsonDocument::fromJson(repaired.toUtf8(), &repairedError);
  if (repairedError.error == QJsonParseError::NoError) {
    if (!document.isObject()) {
      outcome.error = QStringLiteral("The top-level JSON value must be an object.");
      return outcome;
    }
    outcome.plan = document.object();
    outcome.normalizedText = prettyJson(outcome.plan);
    outcome.repairs += lexicalRepairs;
    return outcome;
  }

  fillLocation(candidate, firstError.offset, &outcome.errorLine,
               &outcome.errorColumn);
  int repairedLine = 0;
  int repairedColumn = 0;
  fillLocation(repaired, repairedError.offset, &repairedLine, &repairedColumn);
  outcome.error =
      QStringLiteral("%1 (line %2, column %3). A conservative repair was attempted "
                     "but JSON is still invalid: %4 (line %5, column %6).")
          .arg(firstError.errorString())
          .arg(outcome.errorLine)
          .arg(outcome.errorColumn)
          .arg(repairedError.errorString())
          .arg(repairedLine)
          .arg(repairedColumn);
  outcome.normalizedText = candidate;
  return outcome;
}

QString prettyJson(const QJsonObject &object) {
  return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Indented));
}

} // namespace Prompter
