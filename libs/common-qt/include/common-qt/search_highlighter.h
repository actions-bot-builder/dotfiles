#pragma once

#include <common-qt/text_utils.h>

#include <QAbstractItemView>
#include <QHash>
#include <QLineEdit>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

class QPainter;
class QRect;

namespace CommonUi {

/// Field names the shared delegates ask for; an app may add its own.
namespace SearchField {
inline constexpr char Title[] = "title";
inline constexpr char Subtitle[] = "subtitle";
inline constexpr char HeaderTrailing[] = "headerTrailing";
inline constexpr char Trailing[] = "trailing";
}
using HighlightTerms = QVector<Text::HighlightTerm>;

/// What one query means for painting. `terms` is the fallback used by fields
/// with no entry of their own; an explicit empty list means "paint nothing in
/// this field" (e.g. `title:` must not reach the notes).
struct SearchHighlightSet {
  HighlightTerms terms;
  QHash<QString, HighlightTerms> fields;

  bool isEmpty() const;
  HighlightTerms termsForField(const QString &field) const;
};

/// Holds the terms a search bar's query paints and keeps every attached view
/// repainted when they change.
///
/// The default parser splits a query into whitespace-separated words and keeps
/// double-quoted phrases together. Apps with `field:` syntax install their own
/// parser; apps whose filtering is the authority on what matched (cliphist's
/// regex/case modes) call setHighlightSet() when the filter is applied.
class SearchHighlighter : public QObject {
  Q_OBJECT
public:
  using Parser = std::function<SearchHighlightSet(const QString &query)>;

  explicit SearchHighlighter(QObject *parent = nullptr);

  /// The default parser, also useful from a custom parser for the plain
  /// (unprefixed) part of a query.
  static SearchHighlightSet parsePlainQuery(const QString &query);

  void setParser(Parser parser);
  Parser parser() const { return m_parser; }

  /// Follows the field's text. Passing nullptr detaches the old one.
  void attach(QLineEdit *edit);
  QLineEdit *attachedEdit() const { return m_edit; }

  /// Repaints `view` whenever the terms change.
  void attachView(QAbstractItemView *view);

  void setQuery(const QString &query);
  QString query() const { return m_query; }

  const SearchHighlightSet &highlightSet() const { return m_set; }
  void setHighlightSet(SearchHighlightSet set);

  /// Fallback terms: everything that should be painted when an index does not
  /// paint a named field.
  HighlightTerms terms() const { return m_set.terms; }
  HighlightTerms termsForField(const QString &field) const;

  /// The field's terms that actually occur in `text`. Delegates use this when
  /// they only want to highlight what is painted in a cell.
  HighlightTerms matchingTerms(const QString &field, const QString &text) const;

  /// Paints `text` with the field's terms, using the shared yellow/black
  /// highlight. An empty `field` uses terms().
  void paint(QPainter *painter, const QRect &rect, int alignment, const QString &text,
             const QColor &defaultTextColor, const QString &field = QString()) const;

signals:
  /// The parsed terms changed; attached views are already scheduled to repaint.
  void termsChanged();

private:
  void reparse();

  QPointer<QLineEdit> m_edit;
  QPointer<QAbstractItemView> m_view;
  Parser m_parser;
  QString m_query;
  SearchHighlightSet m_set;
};

}
