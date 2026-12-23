#include "common-qt/search_highlighter.h"

#include "common-qt/model_utils.h"

#include <QAbstractItemView>
#include <QLineEdit>
#include <QPainter>

namespace CommonUi {

bool SearchHighlightSet::isEmpty() const {
  if (!terms.isEmpty()) {
    return false;
  }
  for (auto it = fields.cbegin(); it != fields.cend(); ++it) {
    if (!it.value().isEmpty()) {
      return false;
    }
  }
  return true;
}

HighlightTerms SearchHighlightSet::termsForField(const QString &field) const {
  const auto found = fields.constFind(field);
  if (found != fields.cend()) {
    return found.value();
  }
  return terms;
}

SearchHighlighter::SearchHighlighter(QObject *parent) : QObject(parent) {}

SearchHighlightSet SearchHighlighter::parsePlainQuery(const QString &query) {
  SearchHighlightSet set;
  for (const QString &term : ModelUtils::searchTokens(query)) {
    set.terms.append({term, false, {}});
  }
  return set;
}

void SearchHighlighter::setParser(Parser parser) {
  m_parser = std::move(parser);
  reparse();
}

void SearchHighlighter::attach(QLineEdit *edit) {
  if (m_edit == edit) {
    return;
  }
  if (m_edit) {
    disconnect(m_edit, &QLineEdit::textChanged, this, nullptr);
  }
  m_edit = edit;
  if (m_edit) {
    connect(m_edit, &QLineEdit::textChanged, this, &SearchHighlighter::setQuery);
    setQuery(m_edit->text());
  }
}

void SearchHighlighter::attachView(QAbstractItemView *view) {
  if (m_view == view) {
    return;
  }
  if (m_view) {
    disconnect(this, &SearchHighlighter::termsChanged, m_view, nullptr);
  }
  m_view = view;
  if (m_view) {
    connect(this, &SearchHighlighter::termsChanged, m_view, [this]() {
      if (m_view && m_view->viewport()) {
        m_view->viewport()->update();
      }
    });
  }
}

void SearchHighlighter::setQuery(const QString &query) {
  if (m_query == query) {
    return;
  }
  m_query = query;
  reparse();
}

void SearchHighlighter::setHighlightSet(SearchHighlightSet set) {
  m_set = std::move(set);
  emit termsChanged();
}

void SearchHighlighter::reparse() {
  m_set = m_parser ? m_parser(m_query) : parsePlainQuery(m_query);
  emit termsChanged();
}

HighlightTerms SearchHighlighter::termsForField(const QString &field) const {
  if (field.isEmpty()) {
    return m_set.terms;
  }
  return m_set.termsForField(field);
}

HighlightTerms SearchHighlighter::matchingTerms(const QString &field,
                                                const QString &text) const {
  HighlightTerms matched;
  for (const Text::HighlightTerm &term : termsForField(field)) {
    if (!Text::findHighlightSpans(text, {term}).isEmpty()) {
      matched.append(term);
    }
  }
  return matched;
}

void SearchHighlighter::paint(QPainter *painter, const QRect &rect, int alignment,
                              const QString &text, const QColor &defaultTextColor,
                              const QString &field) const {
  Text::drawHighlightedText(painter, rect, alignment, text, termsForField(field),
                            defaultTextColor);
}

}