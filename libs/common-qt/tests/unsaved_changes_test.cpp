// Behavior tests for unsaved-change and destructive-action prompts.
#include <common-qt/unsaved_changes.h>

#include <common-qt/widgets.h>
#include <QApplication>
#include <QDialog>
#include <QMessageBox>
#include <QPushButton>
#include <QString>
#include <QTimer>
#include <QtTest>

#include <utility>

namespace {

QWidget *activeModalWidget() {
  if (QWidget *modal = QApplication::activeModalWidget()) {
    return modal;
  }
  for (QWidget *widget : QApplication::topLevelWidgets()) {
    if (widget->isVisible() && widget->isModal()) {
      return widget;
    }
  }
  return nullptr;
}

void dismissModalWidget(QWidget *modal) {
  if (auto *dialog = qobject_cast<QDialog *>(modal)) {
    dialog->reject();
  } else if (modal) {
    modal->close();
  }
}

/// Clicks the requested prompt button from the prompt's nested event loop.
/// The timer is owned by this short-lived driver, so it cannot retain a test
/// callback after the test slot returns.
class PromptButtonDriver {
public:
  explicit PromptButtonDriver(QString objectName) : m_objectName(std::move(objectName)) {
    m_timer.setInterval(20);
    QObject::connect(&m_timer, &QTimer::timeout, &m_timer, [this]() { pollModal(); });
    m_timer.start();
  }

  bool buttonClicked() const { return m_buttonClicked; }
  QString failureMessage() const { return m_failureMessage; }

private:
  void pollModal() {
    QWidget *modal = activeModalWidget();
    if (modal) {
      if (auto *button = modal->findChild<QPushButton *>(m_objectName)) {
        m_buttonClicked = true;
        m_timer.stop();
        button->click();
        return;
      }

      m_failureMessage =
          QStringLiteral("Modal prompt did not contain button '%1'").arg(m_objectName);
      m_timer.stop();
      dismissModalWidget(modal);
      return;
    }

    if (++m_attempts >= 250) {
      m_failureMessage = QStringLiteral("Modal prompt did not appear");
      m_timer.stop();
    }
  }

  QString m_objectName;
  QTimer m_timer;
  int m_attempts = 0;
  bool m_buttonClicked = false;
  QString m_failureMessage;
};

class CancelConfirmationDriver {
public:
  CancelConfirmationDriver() {
    m_timer.setInterval(20);
    QObject::connect(&m_timer, &QTimer::timeout, &m_timer, [this]() { pollModal(); });
    m_timer.start();
  }

  bool buttonClicked() const { return m_buttonClicked; }
  bool isWidgetDialog() const { return m_isWidgetDialog; }
  QString failureMessage() const { return m_failureMessage; }

private:
  void pollModal() {
    QWidget *modal = activeModalWidget();
    if (modal) {
      auto *dialog = qobject_cast<QDialog *>(modal);
      m_isWidgetDialog = dialog && !qobject_cast<QMessageBox *>(dialog);
      if (auto *cancel = modal->findChild<QPushButton *>(
              QStringLiteral("confirmActionCancelButton"))) {
        m_buttonClicked = true;
        m_timer.stop();
        cancel->click();
        return;
      }

      m_failureMessage = QStringLiteral("Confirmation dialog did not contain its Cancel button");
      m_timer.stop();
      dismissModalWidget(modal);
      return;
    }

    if (++m_attempts >= 250) {
      m_failureMessage = QStringLiteral("Confirmation dialog did not appear");
      m_timer.stop();
    }
  }

  QTimer m_timer;
  int m_attempts = 0;
  bool m_buttonClicked = false;
  bool m_isWidgetDialog = false;
  QString m_failureMessage;
};

} // namespace

class UnsavedChangesTest : public QObject {
  Q_OBJECT

private slots:
  void saveIsReportedAsSave();
  void discardIsReportedAsDiscard();
  void cancelIsReportedAsCancel();
  void destructiveConfirmationIsAWidgetDialog();
  void destructiveConfirmationReturnsTrueOnlyWhenConfirmed();
};

void UnsavedChangesTest::saveIsReportedAsSave() {
  PromptButtonDriver driver(QStringLiteral("unsavedSaveButton"));
  const auto choice = CommonUi::promptUnsavedChanges(
      nullptr, QStringLiteral("\"notes.md\" has unsaved changes."));
  QVERIFY2(driver.buttonClicked(), qPrintable(driver.failureMessage()));
  QCOMPARE(choice, CommonUi::UnsavedChangesChoice::Save);
}

void UnsavedChangesTest::discardIsReportedAsDiscard() {
  PromptButtonDriver driver(QStringLiteral("unsavedDiscardButton"));
  const auto choice = CommonUi::promptUnsavedChanges(
      nullptr, QStringLiteral("\"notes.md\" has unsaved changes."));
  QVERIFY2(driver.buttonClicked(), qPrintable(driver.failureMessage()));
  QCOMPARE(choice, CommonUi::UnsavedChangesChoice::Discard);
}

void UnsavedChangesTest::cancelIsReportedAsCancel() {
  PromptButtonDriver driver(QStringLiteral("unsavedCancelButton"));
  const auto choice = CommonUi::promptUnsavedChanges(
      nullptr, QStringLiteral("\"notes.md\" has unsaved changes."));
  QVERIFY2(driver.buttonClicked(), qPrintable(driver.failureMessage()));
  QCOMPARE(choice, CommonUi::UnsavedChangesChoice::Cancel);
}

void UnsavedChangesTest::destructiveConfirmationIsAWidgetDialog() {
  CancelConfirmationDriver driver;
  const bool confirmed = CommonUi::confirmDestructiveAction(
      nullptr, QStringLiteral("Delete permanently"),
      QStringLiteral("Permanently delete this file?"), QStringLiteral("Delete"));
  QVERIFY2(driver.buttonClicked(), qPrintable(driver.failureMessage()));
  QVERIFY(driver.isWidgetDialog());
  QVERIFY(!confirmed);
}

void UnsavedChangesTest::destructiveConfirmationReturnsTrueOnlyWhenConfirmed() {
  PromptButtonDriver driver(QStringLiteral("confirmActionButton"));
  const bool confirmed = CommonUi::confirmDestructiveAction(
      nullptr, QStringLiteral("Delete permanently"),
      QStringLiteral("Permanently delete this file?"), QStringLiteral("Delete"));
  QVERIFY2(driver.buttonClicked(), qPrintable(driver.failureMessage()));
  QVERIFY(confirmed);
}

QTEST_MAIN(UnsavedChangesTest)
#include "unsaved_changes_test.moc"
