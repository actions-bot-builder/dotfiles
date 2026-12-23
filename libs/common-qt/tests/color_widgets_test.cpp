// Covers color swatch and field values, signals, and picking behavior.
#include <common-qt/color_field.h>
#include <common-qt/color_swatch_button.h>
#include <common-qt/theme.h>

#include <QApplication>
#include <QColorDialog>
#include <QDialog>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTimer>
#include <QtTest>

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

class ColorDialogDriver {
public:
  explicit ColorDialogDriver(QColor selection) : m_selection(selection) {
    m_timer.setInterval(20);
    QObject::connect(&m_timer, &QTimer::timeout, &m_timer, [this]() { pollModal(); });
    m_timer.start();
  }

  bool dialogSeen() const { return m_dialogSeen; }
  bool actionPerformed() const { return m_actionPerformed; }
  QString failureMessage() const { return m_failureMessage; }

private:
  void pollModal() {
    QWidget *modal = activeModalWidget();
    if (modal) {
      auto *dialog = qobject_cast<QColorDialog *>(modal);
      if (!dialog) {
        m_failureMessage = QStringLiteral("Expected a QColorDialog modal");
        m_timer.stop();
        dismissModalWidget(modal);
        return;
      }

      m_dialogSeen = true;
      m_timer.stop();
      dialog->setCurrentColor(m_selection);
      dialog->accept();
      m_actionPerformed = true;
      return;
    }

    if (++m_attempts >= 250) {
      m_failureMessage = QStringLiteral("Color dialog did not appear");
      m_timer.stop();
    }
  }

  QColor m_selection;
  QTimer m_timer;
  int m_attempts = 0;
  bool m_dialogSeen = false;
  bool m_actionPerformed = false;
  QString m_failureMessage;
};

} // namespace

class ColorWidgetsTest : public QObject {
  Q_OBJECT

private slots:
  void swatchShowsHexAndContrastingText();
  void swatchEmitsThePickedColor();
  void fieldParsesHexAndNamedColors();
  void fieldClearEmitsInvalidColor();
  void fieldSwatchPickedColorReachesTheEdit();
};

void ColorWidgetsTest::swatchShowsHexAndContrastingText() {
  CommonUi::ColorSwatchButton button;
  button.setShowColorText(true);
  button.setColor(QColor(0x11, 0x22, 0x33, 0x80));

  QCOMPARE(button.text(), QStringLiteral("#11223380"));
  // The swatch is the picked colour as an instance fill, not a stylesheet: the
  // style still owns the hairline and the hover lift. The ink is the one that
  // stays readable on that fill.
  QVERIFY(button.styleSheet().isEmpty());
  const QColor filled(0x11, 0x22, 0x33, 0x80);
  QCOMPARE(button.property(CommonUi::StyleProperties::Fill).value<QColor>().rgba(), filled.rgba());
  QCOMPARE(button.property(CommonUi::StyleProperties::Ink).value<QColor>().rgba(),
           CommonUi::contrastTextColor(filled).rgba());
}

void ColorWidgetsTest::swatchEmitsThePickedColor() {
  CommonUi::ColorSwatchButton button;
  button.setColor(QColor(QStringLiteral("#102030")));
  button.setShowAlpha(true);
  QSignalSpy changes(&button, &CommonUi::ColorSwatchButton::colorChanged);

  const QColor selection(0xaa, 0xbb, 0xcc, 0xdd);
  ColorDialogDriver driver(selection);

  button.pickColor();

  QVERIFY2(driver.actionPerformed(), qPrintable(driver.failureMessage()));
  QVERIFY(driver.dialogSeen());
  QCOMPARE(changes.count(), 1);
  QCOMPARE(changes.first().first().value<QColor>().rgba(), selection.rgba());
  QCOMPARE(button.color().rgba(), selection.rgba());
}

void ColorWidgetsTest::fieldParsesHexAndNamedColors() {
  CommonUi::ColorField field;
  QSignalSpy changes(&field, &CommonUi::ColorField::colorChanged);

  field.lineEdit()->setText(QStringLiteral("#11223344"));
  QCOMPARE(field.color(), QColor(0x11, 0x22, 0x33, 0x44));

  field.lineEdit()->setText(QStringLiteral("red"));
  QCOMPARE(field.color(), QColor(Qt::red));
  QCOMPARE(changes.count(), 2);
}

void ColorWidgetsTest::fieldClearEmitsInvalidColor() {
  CommonUi::ColorField field;
  field.setText(QStringLiteral("#112233"));
  QSignalSpy changes(&field, &CommonUi::ColorField::colorChanged);

  auto *clear = field.findChild<QPushButton *>(QStringLiteral("colorFieldClear"));
  QVERIFY(clear);
  clear->click();

  QVERIFY(!field.color().isValid());
  QCOMPARE(changes.count(), 1);
  QVERIFY(!changes.first().first().value<QColor>().isValid());
}

void ColorWidgetsTest::fieldSwatchPickedColorReachesTheEdit() {
  CommonUi::ColorField field;
  field.setText(QStringLiteral("#000000"));

  const QColor selection(0x12, 0x34, 0x56);
  ColorDialogDriver driver(selection);

  field.swatchButton()->pickColor();

  QVERIFY2(driver.actionPerformed(), qPrintable(driver.failureMessage()));
  QVERIFY(driver.dialogSeen());
  QCOMPARE(field.color(), selection);
  QCOMPARE(field.text(), QStringLiteral("#123456"));
}

QTEST_MAIN(ColorWidgetsTest)
#include "color_widgets_test.moc"
