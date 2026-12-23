#include "tabs/component_matrix_tab.h"

#include <common-qt/ui.h>

#include "components/component_catalog.h"

#include <common-qt/widgets.h>

#include <QGroupBox>
#include <QLabel>
#include <QScrollArea>
#include <QSet>
#include <QVBoxLayout>

ComponentMatrixTab::ComponentMatrixTab(QWidget *parent) : QWidget(parent) { setupUi(); }

void ComponentMatrixTab::setupUi() {
  auto *root = new QVBoxLayout(this);
  root->setContentsMargins(8, 8, 8, 8);
  root->setSpacing(6);

  const QVector<StyleDebugger::ComponentGroup> groups = StyleDebugger::componentCatalog();
  int entryCount = 0;
  QSet<QString> components;
  for (const StyleDebugger::ComponentGroup &group : groups) {
    for (const StyleDebugger::ComponentSpec &entry : group.entries) {
      ++entryCount;
      components.insert(entry.componentClass);
    }
  }

  auto *summary =
      new QLabel(QStringLiteral("%1 components · %2 configurations · %3 groups")
                     .arg(components.size())
                     .arg(entryCount)
                     .arg(groups.size()),
                 this);
  CommonUi::setTextStyle(summary, CommonUi::TextStyles::Caption);
  root->addWidget(summary);

  auto *scroll = new QScrollArea(this);
  scroll->setWidgetResizable(true);
  auto *container = new QWidget(scroll);
  m_entriesLayout = new QVBoxLayout(container);
  m_entriesLayout->setContentsMargins(0, 0, 8, 0);
  m_entriesLayout->setSpacing(10);

  for (const StyleDebugger::ComponentGroup &group : groups) {
    auto *box = new QGroupBox(group.title, container);
    auto *boxLayout = new QVBoxLayout(box);
    boxLayout->setSpacing(8);

    for (const StyleDebugger::ComponentSpec &entry : group.entries) {
      auto *row = new QWidget(box);
      auto *rowLayout = new QHBoxLayout(row);
      rowLayout->setSpacing(10);

      // Fixed description column: the configuration's own text never stretches
      // the widget beside it, so the photographs stay comparable.
      auto *description = new QWidget(row);
      description->setFixedWidth(260);
      auto *descriptionLayout = new QVBoxLayout(description);
      descriptionLayout->setContentsMargins(0, 0, 0, 0);
      descriptionLayout->setSpacing(2);

      auto *label = new QLabel(entry.label, description);
      label->setWordWrap(true);
      CommonUi::setTextStyle(label, CommonUi::TextStyles::Title);
      auto *notes = new QLabel(entry.notes, description);
      notes->setWordWrap(true);
      CommonUi::setTextStyle(notes, CommonUi::TextStyles::Caption);

      descriptionLayout->addWidget(label);
      descriptionLayout->addWidget(notes);
      descriptionLayout->addStretch(1);

      QWidget *widget = entry.build(row);
      widget->setObjectName(entry.id);

      rowLayout->addWidget(description);
      rowLayout->addWidget(widget, 1);
      boxLayout->addWidget(row);
    }

    m_entriesLayout->addWidget(box);
  }

  m_entriesLayout->addStretch(1);
  scroll->setWidget(container);
  root->addWidget(scroll, 1);
}
