#include "main_window.h"

#include "main_window_internal.h"

#include <common-qt/prelude.h>
#include <common-qt/ui.h>
#include <common-qt/widgets.h>


namespace Prompter {

void MainWindow::populatePathTable() {
  QPair<QString, int> currentKey;
  bool hasCurrentKey = false;
  int currentColumn = 2;
  if (QTableWidgetItem *selected = pathTable_->currentItem()) {
    currentColumn = selected->column();
    for (const int column : {2, 3}) {
      if (QTableWidgetItem *item = pathTable_->item(pathTable_->currentRow(), column)) {
        const QVariantList metadata = item->data(Qt::UserRole).toList();
        if (metadata.size() == 3) {
          currentKey = {metadata.at(0).toString(), metadata.at(1).toInt()};
          hasCurrentKey = true;
          break;
        }
      }
    }
  }

  loadingTable_ = true;
  pathTable_->setRowCount(0);
  if (!hasPlan_) {
    loadingTable_ = false;
    return;
  }

  struct Record {
    QString section;
    int index;
    QJsonObject item;
  };
  QVector<Record> records;
  for (const QString &section :
       {QStringLiteral("operations"), QStringLiteral("context_requests")}) {
    const QJsonArray items = plan_.value(section).toArray();
    for (qsizetype index = 0; index < items.size(); ++index) {
      if (items.at(index).isObject()) {
        records.append(
            {section, static_cast<int>(index), items.at(index).toObject()});
      }
    }
  }
  std::stable_sort(records.begin(), records.end(), [this](const Record &left,
                                                          const Record &right) {
    const bool leftFailed = failedRows_.contains({left.section, left.index});
    const bool rightFailed = failedRows_.contains({right.section, right.index});
    return leftFailed && !rightFailed;
  });

  int selectedRow = -1;
  for (const Record &record : records) {
    const int row = pathTable_->rowCount();
    pathTable_->insertRow(row);
    if (hasCurrentKey && currentKey == qMakePair(record.section, record.index)) {
      selectedRow = row;
    }
    const bool isOperation = record.section == QStringLiteral("operations");
    const QStringList errors = failedRows_.value({record.section, record.index});
    const bool failed = !errors.isEmpty();
    const QString sectionLabel =
        isOperation ? QStringLiteral("Patch") : QStringLiteral("Context");
    const QString op = record.item.value(QStringLiteral("op")).toString();
    auto *sectionItem = new QTableWidgetItem(sectionLabel);
    QFont sectionFont = sectionItem->font();
    sectionFont.setBold(true);
    sectionItem->setFont(sectionFont);
    if (!failed) {
      sectionItem->setForeground(CommonUi::themeColor(CommonUi::ColorRole::DimText));
    }
    auto *operationItem = new QTableWidgetItem(op);
    if (failed) {
      const QString tooltip = errors.join(QLatin1Char('\n'));
      sectionItem->setToolTip(tooltip);
      operationItem->setToolTip(tooltip);
    }
    pathTable_->setItem(row, 0, sectionItem);
    pathTable_->setItem(row, 1, operationItem);

    QString firstField;
    QString secondField;
    if (op == QStringLiteral("rename")) {
      firstField = QStringLiteral("from");
      secondField = QStringLiteral("to");
    } else if (record.item.contains(QStringLiteral("path")) ||
               op == QStringLiteral("read") || op == QStringLiteral("rg") ||
               op == QStringLiteral("tree") || op == QStringLiteral("ls") ||
               op == QStringLiteral("create") || op == QStringLiteral("update") ||
               op == QStringLiteral("delete")) {
      firstField = QStringLiteral("path");
    }

    const QString firstText = firstField.isEmpty()
                                  ? QStringLiteral("(git args)")
                                  : record.item.value(firstField).toString();
    auto *firstItem = new QTableWidgetItem(firstText);
    if (firstField.isEmpty()) {
      firstItem->setFlags(firstItem->flags() & ~Qt::ItemIsEditable);
    } else {
      firstItem->setData(Qt::UserRole,
                         QVariantList{record.section, record.index, firstField});
    }
    pathTable_->setItem(row, 2, firstItem);

    const QString secondText =
        secondField.isEmpty() ? QString() : record.item.value(secondField).toString();
    auto *secondItem = new QTableWidgetItem(secondText);
    if (secondField.isEmpty()) {
      secondItem->setFlags(secondItem->flags() & ~Qt::ItemIsEditable);
    } else {
      secondItem->setData(Qt::UserRole,
                          QVariantList{record.section, record.index, secondField});
    }
    pathTable_->setItem(row, 3, secondItem);

    // The dry run's own words for this row, or the gathered context preview
    // when loaded from the context history list.
    QString statusText = errors.join(QStringLiteral(" "));
    QString statusTooltip = failed ? errors.join(QLatin1Char('\n')) : QString();
    if (!failed && !isOperation && contextRowStatus_.contains(record.index)) {
      statusText = contextRowStatus_.value(record.index);
      statusTooltip = contextRowTooltips_.value(record.index);
    }
    auto *statusItem = new QTableWidgetItem(statusText);
    statusItem->setFlags(statusItem->flags() & ~Qt::ItemIsEditable);
    if (!statusTooltip.isEmpty()) {
      statusItem->setToolTip(statusTooltip);
    }
    pathTable_->setItem(row, 4, statusItem);

    // A failed operation is a red row rather than a marker inside the label:
    // the colour is what makes it stand out from the entries that passed.
    if (failed) {
      for (QTableWidgetItem *cell :
           {sectionItem, operationItem, firstItem, secondItem, statusItem}) {
        cell->setBackground(failedRowBackground());
        cell->setForeground(failedRowInk());
      }
    }

    // An op that requires its target to already exist also marks the path
    // itself, so a missing file is visible in the column it belongs to.
    const auto markMissingPath = [this, &op](QTableWidgetItem *cell, const QString &field) {
      if (!cell || field.isEmpty() || cell->text().isEmpty()) {
        return;
      }
      const bool mustExist = field == QStringLiteral("path")
                                 ? op != QStringLiteral("create")
                                 : op == QStringLiteral("rename") &&
                                       field == QStringLiteral("from");
      const QString repository = repositoryEdit_->text().trimmed();
      if (!mustExist || repository.isEmpty()) {
        return;
      }
      if (QFileInfo(QDir(repository).absoluteFilePath(cell->text())).exists()) {
        return;
      }
      cell->setBackground(failedRowBackground());
      cell->setForeground(failedRowInk());
      QFont font = cell->font();
      font.setBold(true);
      cell->setFont(font);
    };
    markMissingPath(firstItem, firstField);
    markMissingPath(secondItem, secondField);
  }

  loadingTable_ = false;
  if (selectedRow >= 0) {
    pathTable_->setCurrentCell(selectedRow, currentColumn);
  }
}

void MainWindow::pathCellChanged(int row, int column) {
  if (loadingTable_ || !hasPlan_ || (column != 2 && column != 3)) {
    return;
  }
  QTableWidgetItem *item = pathTable_->item(row, column);
  if (!item) {
    return;
  }
  const QVariantList metadata = item->data(Qt::UserRole).toList();
  if (metadata.size() != 3) {
    return;
  }
  const QString section = metadata.at(0).toString();
  const int index = metadata.at(1).toInt();
  const QString field = metadata.at(2).toString();

  QJsonArray items = plan_.value(section).toArray();
  if (index < 0 || index >= items.size()) {
    return;
  }
  QJsonObject object = items.at(index).toObject();
  object.insert(field, item->text());
  items.replace(index, object);
  plan_.insert(section, items);

  setEditorText(prettyJson(plan_));
  contextRowStatus_.clear();
  contextRowTooltips_.clear();
  schemaErrors_ = loadSchemaErrors(plan_);
  updateApplyButtonState();
  statusBar()->showMessage(
      QStringLiteral("Updated %1[%2].%3 in the JSON.").arg(section).arg(index).arg(field));
  debounceTimer_->start();
}

} // namespace Prompter
