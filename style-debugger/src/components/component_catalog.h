#pragma once

#include <QString>
#include <QVector>

#include <functional>

// Catalog of shared UI components shown by the style debugger.

class QWidget;

namespace StyleDebugger {

/// One row of the component matrix: a single configured instance of a library
/// component.
///
/// `componentClass` names the class the row exercises. The completeness test
/// compares those names against the public headers, so a new visual class
/// without a row (or an allowlist entry explaining why it has none) fails the
/// build instead of quietly going missing from the gallery.
struct ComponentSpec {
  /// Stable slug, unique across the catalog; used by tests and snapshots.
  QString id;
  QString componentClass;
  /// Row heading: the component and the configuration it shows.
  QString label;
  /// What this configuration demonstrates, for whoever reads the gallery.
  QString notes;
  /// Builds one configured instance; the returned widget is owned by `parent`.
  std::function<QWidget *(QWidget *parent)> build;
};

struct ComponentGroup {
  QString title;
  QVector<ComponentSpec> entries;
};

/// The whole matrix, in display order.
///
/// Every row is one entry in one literal table, so adding a component or a
/// configuration is a reviewable one-line change and the gallery, the test and
/// the completeness check all see it at once.
QVector<ComponentGroup> componentCatalog();

/// Classes the gallery deliberately does not build as a grid cell, mapped to
/// the reason. The completeness test requires every other visual class in the
/// library to have an entry.
QVector<QPair<QString, QString>> catalogAllowlist();

} // namespace StyleDebugger
