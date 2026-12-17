#pragma once

#include <QWidget>

class QVBoxLayout;

/// Renders the table-driven component catalog: one row per configured library
/// component, grouped by area.
///
/// The rows come from components/component_catalog.cpp, so this tab never
/// needs editing when a component or a configuration is added; the same table
/// feeds the completeness test.
class ComponentMatrixTab : public QWidget {
  Q_OBJECT
public:
  explicit ComponentMatrixTab(QWidget *parent = nullptr);

signals:
  void statusMessage(const QString &message, bool isError = false);

private:
  void setupUi();

  QVBoxLayout *m_entriesLayout = nullptr;
};
