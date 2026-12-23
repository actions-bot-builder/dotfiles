#include <common-qt/app_ui_scale.h>
#include <common-qt/badge_button.h>
#include <common-qt/button_group.h>
#include <common-qt/color_field.h>
#include <common-qt/confirm_button.h>
#include <common-qt/empty_state.h>
#include <common-qt/equalizer_button.h>
#include <common-qt/feedback_button.h>
#include <common-qt/filter_pill_bar.h>
#include <common-qt/meter_bar.h>
#include <common-qt/score_badge.h>
#include <common-qt/tag_chip_editor.h>

#include <QLineEdit>
#include <QSignalSpy>
#include <QtTest>

/// Behaviour of the controls the gallery shows but no suite covered: segment
/// groups, filter pills, the two feedback buttons, the scale stepper, the
/// colour field, tag chips, the meter and the score pill.
class ControlWidgetsTest : public QObject {
  Q_OBJECT

private slots:
  void buttonGroupSelectsById_data();
  void buttonGroupSelectsById();
  void buttonGroupAllowsMultipleChecksWithoutExclusive();
  void filterPillBarAppliesBadges_data();
  void filterPillBarAppliesBadges();
  void filterPillBarReportsSelectionChanges();
  void confirmButtonArmsThenConfirms();
  void confirmButtonRevertsAfterTimeout();
  void feedbackButtonShowsThenRestores();
  void badgeButtonTracksPendingChanges();
  void uiScaleSelectorRoundTripsOfferedSteps_data();
  void uiScaleSelectorRoundTripsOfferedSteps();
  void colorFieldParsesTextAndReportsInvalid();
  void tagChipEditorHonoursEditability();
  void meterBarClampsToItsRange();
  void scoreBadgeKeepsItsScore();
  void emptyStateTriggersItsAction();
};

void ControlWidgetsTest::buttonGroupSelectsById_data() {
  QTest::addColumn<bool>("checkable");
  QTest::addColumn<int>("checkedId");

  QTest::newRow("checkable") << true << 1;
  QTest::newRow("not checkable") << false << -1;
}

void ControlWidgetsTest::buttonGroupSelectsById() {
  QFETCH(bool, checkable);
  QFETCH(int, checkedId);

  CommonUi::ButtonGroup group(CommonUi::ButtonSize::S);
  group.resize(240, 32);
  group.show();
  QVERIFY(QTest::qWaitForWindowExposed(&group));

  QPushButton *first = group.addButton(QStringLiteral("One"), 0, checkable);
  QPushButton *second = group.addButton(QStringLiteral("Two"), 1, checkable);
  QVERIFY(first && second);
  QCOMPARE(group.buttons().size(), 2);
  QCOMPARE(group.button(1), second);

  group.setCheckedId(checkedId);
  QCOMPARE(group.checkedId(), checkedId);

  QSignalSpy clicked(&group, &CommonUi::ButtonGroup::buttonClicked);
  QTest::mouseClick(second, Qt::LeftButton);
  QCOMPARE(clicked.count(), 1);
  QCOMPARE(clicked.takeFirst().at(0).toInt(), 1);
  QCOMPARE(group.checkedId(), checkable ? 1 : -1);
}

void ControlWidgetsTest::buttonGroupAllowsMultipleChecksWithoutExclusive() {
  CommonUi::ButtonGroup group(CommonUi::ButtonSize::M);
  group.addButton(QStringLiteral("Bold"), 0);
  group.addButton(QStringLiteral("Italic"), 1);
  group.setExclusive(false);
  QVERIFY(!group.isExclusive());

  group.button(0)->setChecked(true);
  group.button(1)->setChecked(true);
  QVERIFY(group.button(0)->isChecked());
  QVERIFY(group.button(1)->isChecked());
}

void ControlWidgetsTest::filterPillBarAppliesBadges_data() {
  QTest::addColumn<int>("count");
  QTest::addColumn<int>("expectedBadge");

  QTest::newRow("count") << 12 << 12;
  QTest::newRow("zero") << 0 << 0;
  QTest::newRow("cleared") << -1 << -1;
}

void ControlWidgetsTest::filterPillBarAppliesBadges() {
  QFETCH(int, count);
  QFETCH(int, expectedBadge);

  CommonUi::FilterPillBar bar;
  QPushButton *all = bar.addPill(0, QStringLiteral("All"));
  QPushButton *missing = bar.addPill(1, QStringLiteral("Missing"));
  QVERIFY(all && missing);
  QCOMPARE(bar.pills().size(), 2);

  bar.setPillBadge(1, count);
  QCOMPARE(bar.pillBadge(1), expectedBadge);
  if (count >= 0) {
    QVERIFY(missing->text().contains(QString::number(count)));
  } else {
    QVERIFY(!missing->text().contains(QLatin1Char('(')));
  }
}

void ControlWidgetsTest::filterPillBarReportsSelectionChanges() {
  CommonUi::FilterPillBar bar;
  bar.addPill(0, QStringLiteral("All"));
  bar.addPill(1, QStringLiteral("Missing"));
  bar.resize(240, 32);
  bar.show();
  QVERIFY(QTest::qWaitForWindowExposed(&bar));
  QCOMPARE(bar.checkedId(), -1);

  // The setter is the quiet path: callers restoring state do not want the
  // signal that a user's click sends.
  QSignalSpy changed(&bar, &CommonUi::FilterPillBar::selectionChanged);
  bar.setCheckedId(1);
  QCOMPARE(bar.checkedId(), 1);
  QCOMPARE(changed.count(), 0);

  QTest::mouseClick(bar.pill(0), Qt::LeftButton);
  QCOMPARE(bar.checkedId(), 0);
  QCOMPARE(changed.count(), 1);
  QCOMPARE(changed.takeFirst().at(0).toInt(), 0);

  bar.setCheckedId(-1);
  QCOMPARE(bar.checkedId(), -1);
  QCOMPARE(changed.count(), 0);
}

void ControlWidgetsTest::confirmButtonArmsThenConfirms() {
  CommonUi::ConfirmButton button(QStringLiteral("Delete"), QStringLiteral("Confirm?"));
  button.resize(160, 32);
  button.show();
  QVERIFY(QTest::qWaitForWindowExposed(&button));
  button.setContext(QStringLiteral("row-7"));

  QSignalSpy confirmed(&button, &CommonUi::ConfirmButton::confirmed);
  QSignalSpy confirmedWithContext(&button, &CommonUi::ConfirmButton::confirmedWithContext);

  QTest::mouseClick(&button, Qt::LeftButton);
  QVERIFY(button.isConfirming());
  QCOMPARE(button.text(), QStringLiteral("Confirm?"));
  QCOMPARE(confirmed.count(), 0);

  QTest::mouseClick(&button, Qt::LeftButton);
  QCOMPARE(confirmed.count(), 1);
  QCOMPARE(confirmedWithContext.count(), 1);
  QCOMPARE(confirmedWithContext.takeFirst().at(0).toString(), QStringLiteral("row-7"));
  QVERIFY(!button.isConfirming());
  QCOMPARE(button.text(), QStringLiteral("Delete"));
}

void ControlWidgetsTest::confirmButtonRevertsAfterTimeout() {
  CommonUi::ConfirmButton button(QStringLiteral("Remove"), QStringLiteral("Sure?"));
  button.setConfirmTimeoutMs(40);
  button.show();
  QVERIFY(QTest::qWaitForWindowExposed(&button));

  button.click();
  QVERIFY(button.isConfirming());
  QTRY_VERIFY_WITH_TIMEOUT(!button.isConfirming(), 2000);
  QCOMPARE(button.text(), QStringLiteral("Remove"));
}

void ControlWidgetsTest::feedbackButtonShowsThenRestores() {
  CommonUi::FeedbackButton button(QStringLiteral("Copy"), QStringLiteral("Copied!"));
  button.setResetTimeoutMs(40);
  button.show();
  QVERIFY(QTest::qWaitForWindowExposed(&button));

  button.click();
  QVERIFY(button.isShowingFeedback());
  QCOMPARE(button.text(), QStringLiteral("Copied!"));
  QTRY_VERIFY_WITH_TIMEOUT(!button.isShowingFeedback(), 2000);
  QCOMPARE(button.text(), QStringLiteral("Copy"));

  button.showFeedback(QStringLiteral("Custom"));
  QCOMPARE(button.text(), QStringLiteral("Custom"));
  button.reset();
  QCOMPARE(button.text(), QStringLiteral("Copy"));
}

void ControlWidgetsTest::badgeButtonTracksPendingChanges() {
  CommonUi::BadgeButton button(QStringLiteral("Equalizer"));
  QVERIFY(!button.changesPending());
  button.setChangesPending(true);
  QVERIFY(button.changesPending());

  CommonUi::EqualizerButton equalizer;
  equalizer.setChangesPending(true);
  QVERIFY(equalizer.changesPending());
}

void ControlWidgetsTest::uiScaleSelectorRoundTripsOfferedSteps_data() {
  QTest::addColumn<int>("percent");

  for (const int percent : {100, 125, 150, 200}) {
    QTest::newRow(qPrintable(QString::number(percent))) << percent;
  }
}

void ControlWidgetsTest::uiScaleSelectorRoundTripsOfferedSteps() {
  QFETCH(int, percent);

  CommonUi::UiScaleSelector selector;
  QSignalSpy changed(&selector, &CommonUi::UiScaleSelector::percentChanged);

  selector.setPercent(percent);
  QCOMPARE(selector.percent(), percent);
  if (percent != 100) {
    QCOMPARE(changed.count(), 1);
    QCOMPARE(changed.takeFirst().at(0).toInt(), percent);
  }
}

void ControlWidgetsTest::colorFieldParsesTextAndReportsInvalid() {
  CommonUi::ColorField field;
  field.resize(240, 32);
  field.show();
  QVERIFY(QTest::qWaitForWindowExposed(&field));
  auto *edit = field.findChild<QLineEdit *>();
  QVERIFY(edit);

  QSignalSpy changed(&field, &CommonUi::ColorField::colorChanged);
  field.setColor(Qt::red);
  QCOMPARE(field.color(), QColor(Qt::red));
  QCOMPARE(field.text(), QStringLiteral("#FF0000"));
  QCOMPARE(changed.count(), 0);

  // Only an edit the user makes is reported; the setters stay quiet.
  edit->clear();
  QTest::keyClicks(edit, QStringLiteral("#00ff00"));
  QCOMPARE(field.color(), QColor(Qt::green));
  QVERIFY(changed.count() >= 1);
  QCOMPARE(changed.last().at(0).value<QColor>(), QColor(Qt::green));

  changed.clear();
  edit->clear();
  QTest::keyClicks(edit, QStringLiteral("not a colour"));
  QVERIFY(!field.color().isValid());
  QVERIFY(changed.count() >= 1);
  QVERIFY(!changed.last().at(0).value<QColor>().isValid());
}

void ControlWidgetsTest::tagChipEditorHonoursEditability() {
  CommonUi::TagChipEditor editor;
  QSignalSpy changed(&editor, &CommonUi::TagChipEditor::tagsChanged);

  QVERIFY(editor.addTag(QStringLiteral("CORE")));
  QCOMPARE(editor.tags(), QStringList{QStringLiteral("CORE")});
  QCOMPARE(changed.count(), 1);

  QVERIFY(!editor.addTag(QStringLiteral("CORE")));
  QCOMPARE(editor.tags().size(), 1);
  QCOMPARE(changed.count(), 1);

  // Editability gates the inline input, not the programmatic API: a tag added
  // by a drop or a paste still lands on a read-only chip row.
  editor.setEditable(false);
  QVERIFY(!editor.isEditable());
  QVERIFY(editor.addTag(QStringLiteral("UI")));
  QCOMPARE(editor.tags(), (QStringList{QStringLiteral("CORE"), QStringLiteral("UI")}));
  QCOMPARE(changed.count(), 2);
}

void ControlWidgetsTest::meterBarClampsToItsRange() {
  CommonUi::MeterBar bar;
  bar.setRange(0, 100);
  bar.setValue(50);
  QCOMPARE(bar.minimum(), 0);
  QCOMPARE(bar.maximum(), 100);
  QCOMPARE(bar.value(), 50);
  QCOMPARE(bar.fraction(), 0.5);

  bar.setValue(200);
  QCOMPARE(bar.fraction(), 1.0);
  bar.setValue(-10);
  QCOMPARE(bar.fraction(), 0.0);

  bar.setRange(40, 60);
  bar.setValue(50);
  QCOMPARE(bar.fraction(), 0.5);
}

void ControlWidgetsTest::scoreBadgeKeepsItsScore() {
  CommonUi::ScoreBadge badge;
  badge.setScore(7.5, QStringLiteral("7.5"));
  QCOMPARE(badge.score(), 7.5);
  QCOMPARE(badge.text(), QStringLiteral("7.5"));

  // Out-of-range values are still described by the same pill; the painted
  // palette is clamped, the stored score is what the caller passed.
  badge.setScore(12.0, QStringLiteral("12.0"));
  QCOMPARE(badge.score(), 12.0);
}

void ControlWidgetsTest::emptyStateTriggersItsAction() {
  CommonUi::EmptyState state;
  state.setTitle(QStringLiteral("Nothing here"));
  state.setMessage(QStringLiteral("Add a folder to start."));

  int triggered = 0;
  state.setAction(QStringLiteral("Add folder"), [&triggered] { ++triggered; });
  state.resize(320, 220);
  state.show();
  QVERIFY(QTest::qWaitForWindowExposed(&state));

  const auto buttons = state.findChildren<QPushButton *>();
  QVERIFY2(!buttons.isEmpty(), "the action did not add a button");
  QSignalSpy action(&state, &CommonUi::EmptyState::actionTriggered);
  QTest::mouseClick(buttons.first(), Qt::LeftButton);
  QCOMPARE(action.count(), 1);
  QCOMPARE(triggered, 1);

  state.clearAction();
  for (const QPushButton *button : state.findChildren<QPushButton *>()) {
    QVERIFY(!button->isVisible());
  }
}

QTEST_MAIN(ControlWidgetsTest)
#include "control_widgets_test.moc"
