#pragma once

#include <common-qt/auto_save_buffer.h>

// KF6SyntaxHighlighting is optional in the library build; the adapter exists
// only when the header it wraps does. Shiboken's parser does not receive the
// CMake compile definitions, so the KSyntaxHighlighting header is also probed
// directly.
#if defined(HAVE_KF6_SYNTAX_HIGHLIGHTING)
#define COMMONUI_PYTHON_HAS_SYNTAX_HIGHLIGHTING 1
#elif defined(__has_include)
#if __has_include(<KSyntaxHighlighting/SyntaxHighlighter>)
#define COMMONUI_PYTHON_HAS_SYNTAX_HIGHLIGHTING 1
#endif
#endif

#if defined(COMMONUI_PYTHON_HAS_SYNTAX_HIGHLIGHTING)
#include <common-qt/syntax_highlighter.h>
#endif

#include <QObject>
#include <QString>
#include <QTextDocument>

namespace CommonUi {

/// Shiboken-friendly QString surface for the native debounced save buffer.
class TextAutoSaveBuffer final : public QObject {
  Q_OBJECT

public:
  explicit TextAutoSaveBuffer(int debounceMs, QObject *parent = nullptr)
      : QObject(parent),
        m_buffer(debounceMs, [this](const QString &key, const QString &value) {
          emit committed(key, value);
        }) {}

  void stage(const QString &key, const QString &value) { m_buffer.stage(key, value); }
  void flushNow() { m_buffer.flushNow(); }
  bool isDirty(const QString &key) const { return m_buffer.isDirty(key); }
  bool hasPendingWrites() const { return m_buffer.hasPendingWrites(); }
  void discard(const QString &key) { m_buffer.discard(key); }
  void discardAll() { m_buffer.discardAll(); }
  QStringList dirtyKeys() const { return m_buffer.dirtyKeys(); }
  int debounceInterval() const { return m_buffer.debounceInterval(); }
  void setDebounceInterval(int msec) { m_buffer.setDebounceInterval(msec); }

signals:
  void committed(const QString &key, const QString &value);

private:
  AutoSaveBuffer<QString> m_buffer;
};

#if defined(COMMONUI_PYTHON_HAS_SYNTAX_HIGHLIGHTING)
/// Keeps KSyntaxHighlighting's implementation behind a QObject type Shiboken can wrap.
class SyntaxHighlighterAdapter final : public QObject {
public:
  explicit SyntaxHighlighterAdapter(QTextDocument *document,
                                    const QString &definitionName = QString(),
                                    QObject *parent = nullptr)
      : QObject(parent), m_highlighter(new SyntaxHighlighter(document, definitionName)) {
    m_highlighter->setParent(this);
  }

  void setDefinitionName(const QString &name) { m_highlighter->setDefinitionName(name); }
  void rehighlight() { m_highlighter->rehighlight(); }
  void setText(const QString &text) { m_highlighter->setText(text); }
  bool setDefinitionForFile(const QString &filePath, const QString &text) {
    return m_highlighter->setDefinitionForFile(filePath, text);
  }

private:
  SyntaxHighlighter *m_highlighter;
};
#endif

} // namespace CommonUi
