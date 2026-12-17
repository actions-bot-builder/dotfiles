#include "tabs/standard_widgets_tab.h"
#include <common-qt/design_tokens.h>
#include <common-qt/ui.h>


#include <QButtonGroup>
#include <QCalendarWidget>
#include <common-qt/widgets.h>
#include <QCommandLinkButton>
#include <QDateEdit>
#include <QDateTimeEdit>
#include <QDial>
#include <QFontComboBox>
#include <QKeySequenceEdit>
#include <QLCDNumber>
#include <QRadioButton>
#include <QTextBrowser>
#include <QTimeEdit>

StandardWidgetsTab::StandardWidgetsTab(QWidget *parent) : QScrollArea(parent) {
  setWidgetResizable(true);
  setupUi();
}

void StandardWidgetsTab::setupUi() {
  auto *container = new QWidget(this);
  auto *grid = new QGridLayout(container);
  grid->setContentsMargins(12, 12, 12, 12);
  grid->setSpacing(12);

  // Group 1: Push Buttons & Combinations
  auto *btnGroup = new QGroupBox(QStringLiteral("QPushButton && SmallButton Variants"), container);
  auto *btnLayout = new QVBoxLayout(btnGroup);
  btnLayout->setSpacing(6);

  auto *stdBtn = new QPushButton(QStringLiteral("Standard QPushButton"), btnGroup);
  connect(stdBtn, &QPushButton::clicked, this,
          [this]() { emit statusMessage(QStringLiteral("Standard QPushButton clicked")); });
  btnLayout->addWidget(stdBtn);

  // The shared variants, not a per-button snippet: a stylesheet on the widget
  // hands its size hint to QStyleSheetStyle, which drops the control height the
  // rest of the buttons in the row use.
  auto *accentBtn = new QPushButton(QStringLiteral("Accent Primary Action"), btnGroup);
  CommonUi::setStyleVariant(accentBtn, CommonUi::StyleVariant::Success);
  connect(accentBtn, &QPushButton::clicked, this,
          [this]() { emit statusMessage(QStringLiteral("Accent button clicked")); });
  btnLayout->addWidget(accentBtn);

  auto *warningBtn = new QPushButton(QStringLiteral("Warning / Remove Action"), btnGroup);
  CommonUi::setStyleVariant(warningBtn, CommonUi::StyleVariant::Danger);
  btnLayout->addWidget(warningBtn);

  auto *toggleBtn = new QPushButton(QStringLiteral("Checkable Button (Toggle On)"), btnGroup);
  toggleBtn->setCheckable(true);
  toggleBtn->setChecked(true);
  btnLayout->addWidget(toggleBtn);

  auto *disabledBtn = new QPushButton(QStringLiteral("Disabled QPushButton"), btnGroup);
  disabledBtn->setEnabled(false);
  btnLayout->addWidget(disabledBtn);

  auto *smallBtnRow = new QHBoxLayout();
  smallBtnRow->addWidget(new CommonUi::SmallButton(QStringLiteral("SmallButton"), btnGroup));
  smallBtnRow->addWidget(new CommonUi::SmallButton(
      CommonUi::Icons::themeIcon({QStringLiteral("document-save")}, QStyle::SP_DialogSaveButton),
      QStringLiteral("Save"), btnGroup));
  auto *disabledSmall = new CommonUi::SmallButton(QStringLiteral("Disabled"), btnGroup);
  disabledSmall->setEnabled(false);
  smallBtnRow->addWidget(disabledSmall);

  // A button off its default value re-inks long before its owner opens a
  // popover to say what changed.
  auto *changedSmall = new CommonUi::BadgeButton(QStringLiteral("Changed"), btnGroup);
  changedSmall->setChangesPending(true);
  smallBtnRow->addWidget(changedSmall);
  btnLayout->addLayout(smallBtnRow);

  auto *toolBtnRow = new QHBoxLayout();
  auto *tb1 = new QToolButton(btnGroup);
  tb1->setText(QStringLiteral("ToolButton"));
  toolBtnRow->addWidget(tb1);

  auto *tb2 = new QToolButton(btnGroup);
  tb2->setText(QStringLiteral("AutoRaise"));
  tb2->setAutoRaise(true);
  toolBtnRow->addWidget(tb2);

  auto *tbMenu = new QToolButton(btnGroup);
  tbMenu->setText(QStringLiteral("Menu Action ▾"));
  tbMenu->setPopupMode(QToolButton::InstantPopup);
  auto *popupMenu = new QMenu(tbMenu);
  popupMenu->addAction(QStringLiteral("Popup Item 1"));
  popupMenu->addAction(QStringLiteral("Popup Item 2"));
  tbMenu->setMenu(popupMenu);
  toolBtnRow->addWidget(tbMenu);

  btnLayout->addLayout(toolBtnRow);

  // Exclusive Segmented Button Row (QButtonGroup)
  btnLayout->addSpacing(4);
  btnLayout->addWidget(new QLabel(QStringLiteral("Segmented QButtonGroup Selection:"), btnGroup));
  auto *segmentRow = new QHBoxLayout();
  segmentRow->setSpacing(0);
  auto *segGroup = new QButtonGroup(btnGroup);
  segGroup->setExclusive(true);
  const QString segments[] = {QStringLiteral("Day"), QStringLiteral("Week"),
                              QStringLiteral("Month"), QStringLiteral("Year")};
  const CommonUi::SegmentPosition positions[] = {
      CommonUi::SegmentPosition::First, CommonUi::SegmentPosition::Middle,
      CommonUi::SegmentPosition::Middle, CommonUi::SegmentPosition::Last};
  for (int i = 0; i < 4; ++i) {
    auto *sb = new QPushButton(segments[i], btnGroup);
    sb->setCheckable(true);
    CommonUi::setSegmentPosition(sb, positions[i]);
    if (i == 1)
      sb->setChecked(true);
    segGroup->addButton(sb, i);
    segmentRow->addWidget(sb);
  }
  btnLayout->addLayout(segmentRow);

  grid->addWidget(btnGroup, 0, 0);

  // Group 2: CheckBoxes & Radios
  auto *toggleGroup = new QGroupBox(QStringLiteral("QCheckBox && QRadioButton Controls"), container);
  auto *toggleLayout = new QVBoxLayout(toggleGroup);

  toggleLayout->addWidget(new QCheckBox(QStringLiteral("Unchecked QCheckBox"), toggleGroup));
  auto *checkedBox = new QCheckBox(QStringLiteral("Checked QCheckBox"), toggleGroup);
  checkedBox->setChecked(true);
  toggleLayout->addWidget(checkedBox);

  auto *tristateBox = new QCheckBox(QStringLiteral("Tristate (Partially Checked)"), toggleGroup);
  tristateBox->setTristate(true);
  tristateBox->setCheckState(Qt::PartiallyChecked);
  toggleLayout->addWidget(tristateBox);

  auto *disabledCheck = new QCheckBox(QStringLiteral("Disabled Checked"), toggleGroup);
  disabledCheck->setChecked(true);
  disabledCheck->setEnabled(false);
  toggleLayout->addWidget(disabledCheck);

  auto *disabledUncheck = new QCheckBox(QStringLiteral("Disabled Unchecked"), toggleGroup);
  disabledUncheck->setChecked(false);
  disabledUncheck->setEnabled(false);
  toggleLayout->addWidget(disabledUncheck);

  toggleLayout->addSpacing(8);
  auto *radio1 = new QRadioButton(QStringLiteral("Radio Option A (Active)"), toggleGroup);
  radio1->setChecked(true);
  auto *radio2 = new QRadioButton(QStringLiteral("Radio Option B"), toggleGroup);
  auto *radio3 = new QRadioButton(QStringLiteral("Radio Option C (Disabled)"), toggleGroup);
  radio3->setEnabled(false);
  toggleLayout->addWidget(radio1);
  toggleLayout->addWidget(radio2);
  toggleLayout->addWidget(radio3);
  grid->addWidget(toggleGroup, 0, 1);

  // Group 3: Text Inputs & Inline Validation Combinations
  auto *inputGroup =
      new QGroupBox(QStringLiteral("QLineEdit && QComboBox Validation States"), container);
  auto *inputLayout = new QVBoxLayout(inputGroup);

  auto *normalEdit = new QLineEdit(inputGroup);
  normalEdit->setPlaceholderText(QStringLiteral("Standard QLineEdit with placeholder…"));
  inputLayout->addWidget(normalEdit);

  auto *clearEdit = new QLineEdit(QStringLiteral("Editable text with clear button"), inputGroup);
  clearEdit->setClearButtonEnabled(true);
  inputLayout->addWidget(clearEdit);

  // Attached button action in line edit
  auto *actionRow = new QHBoxLayout();
  auto *actEdit = new QLineEdit(QStringLiteral("~/Projects/my-app"), inputGroup);
  auto *actBtn = new CommonUi::SmallButton(QStringLiteral("Browse"), inputGroup);
  actionRow->addWidget(actEdit, 1);
  actionRow->addWidget(actBtn);
  inputLayout->addLayout(actionRow);

  auto *validEdit =
      new QLineEdit(QStringLiteral("Valid input: /home/user/Documents"), inputGroup);
  CommonUi::setTextStyle(validEdit,
                         {CommonUi::ColorRole::SuccessText, CommonUi::FontScale::Inherit});
  inputLayout->addWidget(validEdit);

  auto *errorEdit =
      new QLineEdit(QStringLiteral("Error: Invalid directory path not found"), inputGroup);
  CommonUi::setValidationError(errorEdit);
  inputLayout->addWidget(errorEdit);

  auto *pwdEdit = new QLineEdit(QStringLiteral("Example password"), inputGroup);
  pwdEdit->setEchoMode(QLineEdit::Password);
  inputLayout->addWidget(pwdEdit);

  auto *disabledEdit = new QLineEdit(QStringLiteral("Disabled Line Edit"), inputGroup);
  disabledEdit->setEnabled(false);
  inputLayout->addWidget(disabledEdit);

  auto *combo1 = new QComboBox(inputGroup);
  combo1->addItems({QStringLiteral("Selection Option 1"), QStringLiteral("Selection Option 2"),
                    QStringLiteral("Selection Option 3")});
  inputLayout->addWidget(combo1);

  auto *combo2 = new QComboBox(inputGroup);
  combo2->setEditable(true);
  combo2->addItems(
      {QStringLiteral("Editable Combo Entry A"), QStringLiteral("Editable Combo Entry B")});
  inputLayout->addWidget(combo2);

  grid->addWidget(inputGroup, 0, 2);

  // Group 4: Numeric, Sliders & Progress
  auto *numericGroup =
      new QGroupBox(QStringLiteral("Numeric, Sliders, Dials && Progress"), container);
  auto *numericLayout = new QVBoxLayout(numericGroup);

  auto *spinRow = new QHBoxLayout();
  auto *spin1 = new QSpinBox(numericGroup);
  spin1->setRange(0, 1000);
  spin1->setValue(42);
  spin1->setPrefix(QStringLiteral("$ "));
  spinRow->addWidget(spin1);

  auto *dspin = new QDoubleSpinBox(numericGroup);
  dspin->setRange(0.0, 100.0);
  dspin->setValue(75.5);
  dspin->setSuffix(QStringLiteral(" %"));
  spinRow->addWidget(dspin);

  auto *disabledSpin = new QSpinBox(numericGroup);
  disabledSpin->setValue(10);
  disabledSpin->setEnabled(false);
  spinRow->addWidget(disabledSpin);
  numericLayout->addLayout(spinRow);

  auto *sliderRow = new QHBoxLayout();
  auto *hSlider = new QSlider(Qt::Horizontal, numericGroup);
  hSlider->setRange(0, 100);
  hSlider->setValue(65);
  hSlider->setTickPosition(QSlider::TicksBelow);
  hSlider->setTickInterval(10);
  sliderRow->addWidget(hSlider, 1);

  auto *dial = new QDial(numericGroup);
  dial->setRange(0, 100);
  dial->setValue(65);
  dial->setNotchesVisible(true);
  dial->setFixedSize(CommonUi::DesignTokens::Slider::DialControlSize,
                     CommonUi::DesignTokens::Slider::DialControlSize);
  sliderRow->addWidget(dial);

  auto *lcd = new QLCDNumber(numericGroup);
  lcd->setSegmentStyle(QLCDNumber::Flat);
  lcd->display(65);
  lcd->setFixedHeight(CommonUi::DesignTokens::Geometry::ControlHeightPx
                       + CommonUi::DesignTokens::Spacing::Space6);
  connect(hSlider, &QSlider::valueChanged, lcd, QOverload<int>::of(&QLCDNumber::display));
  connect(hSlider, &QSlider::valueChanged, dial, &QDial::setValue);
  connect(dial, &QDial::valueChanged, hSlider, &QSlider::setValue);
  sliderRow->addWidget(lcd);
  numericLayout->addLayout(sliderRow);

  auto *vSliderRow = new QHBoxLayout();
  auto *vSlider1 = new QSlider(Qt::Vertical, numericGroup);
  vSlider1->setRange(0, 100);
  vSlider1->setValue(80);
  vSlider1->setFixedHeight(CommonUi::DesignTokens::Slider::VerticalLength);
  vSliderRow->addWidget(vSlider1);

  auto *vProg = new QProgressBar(numericGroup);
  vProg->setOrientation(Qt::Vertical);
  vProg->setRange(0, 100);
  vProg->setValue(80);
  vProg->setFixedSize(CommonUi::DesignTokens::Geometry::ControlHeightPx
                          - CommonUi::DesignTokens::Spacing::Space2,
                      CommonUi::DesignTokens::Slider::VerticalLength);
  connect(vSlider1, &QSlider::valueChanged, vProg, &QProgressBar::setValue);
  vSliderRow->addWidget(vProg);

  auto *progCol = new QVBoxLayout();
  auto *hProg = new QProgressBar(numericGroup);
  hProg->setRange(0, 100);
  hProg->setValue(65);
  connect(hSlider, &QSlider::valueChanged, hProg, &QProgressBar::setValue);
  progCol->addWidget(hProg);

  auto *busyProg = new QProgressBar(numericGroup);
  busyProg->setRange(0, 0); // Indeterminate
  busyProg->setFixedHeight(CommonUi::DesignTokens::Spacing::Space16);
  progCol->addWidget(busyProg);
  vSliderRow->addLayout(progCol, 1);

  numericLayout->addLayout(vSliderRow);

  // Standalone QScrollBar widgets
  auto *sbRow = new QHBoxLayout();
  auto *hScroll = new QScrollBar(Qt::Horizontal, numericGroup);
  hScroll->setRange(0, 100);
  hScroll->setValue(40);
  sbRow->addWidget(hScroll, 1);
  numericLayout->addLayout(sbRow);

  grid->addWidget(numericGroup, 1, 0);

  // Group 5: Date, Time & Calendar
  auto *dateGroup = new QGroupBox(QStringLiteral("QDateTimeEdit && Calendar"), container);
  auto *dateLayout = new QVBoxLayout(dateGroup);

  // A fixed sample, not "now": this gallery is the shared snapshots' reference,
  // and the current time would make those depend on when they run.
  const QDateTime sample(QDate(2025, 11, 19), QTime(15, 41));

  auto *dtEdit = new QDateTimeEdit(sample, dateGroup);
  dtEdit->setCalendarPopup(true);
  dateLayout->addWidget(dtEdit);

  auto *dateRow = new QHBoxLayout();
  auto *dEdit = new QDateEdit(sample.date(), dateGroup);
  dEdit->setCalendarPopup(true);
  dateRow->addWidget(dEdit);

  auto *tEdit = new QTimeEdit(sample.time(), dateGroup);
  dateRow->addWidget(tEdit);
  dateLayout->addLayout(dateRow);

  auto *calendar = new QCalendarWidget(dateGroup);
  calendar->setGridVisible(true);
  calendar->setVerticalHeaderFormat(QCalendarWidget::NoVerticalHeader);
  calendar->setSelectedDate(sample.date());
  dateLayout->addWidget(calendar);
  grid->addWidget(dateGroup, 1, 1);

  // Group 6: Typography, Badges & Checkable Groups
  auto *labelGroup =
      new QGroupBox(QStringLiteral("Typography, Badges && Checkable Groups"), container);
  auto *labelLayout = new QVBoxLayout(labelGroup);

  auto *h1 = new QLabel(QStringLiteral("Heading 1 — 15px Bold Accent"), labelGroup);
  h1->setStyleSheet(
      CommonUi::themedQss(QStringLiteral("color: @accent; font-size: 15px; font-weight: bold;")));
  labelLayout->addWidget(h1);

  auto *h2 = new QLabel(QStringLiteral("Section Heading — 12px DemiBold"), labelGroup);
  h2->setStyleSheet(
      CommonUi::themedQss(QStringLiteral("color: @accent; font-weight: bold; font-size: @font-sm;")));
  labelLayout->addWidget(h2);

  labelLayout->addWidget(
      new QLabel(QStringLiteral("Standard Body Text (@text on @window)"), labelGroup));

  auto *muted = new QLabel(QStringLiteral("Muted descriptive text (@muted)"), labelGroup);
  CommonUi::setTextStyle(muted, CommonUi::TextStyles::Caption);
  labelLayout->addWidget(muted);

  auto *badgeRow = new QHBoxLayout();
  auto *b1 = new QLabel(QStringLiteral(" SUCCESS "), labelGroup);
  b1->setStyleSheet(CommonUi::themedQss(
      QStringLiteral("background: @success; color: @on-accent; border-radius: @radius-xs; font-weight: "
                     "bold; font-size: 10px; padding: @space-2 @space-4;")));
  auto *b2 = new QLabel(QStringLiteral(" WARNING "), labelGroup);
  b2->setStyleSheet(CommonUi::themedQss(
      QStringLiteral("background: @warning; color: @on-accent; border-radius: @radius-xs; font-weight: "
                     "bold; font-size: 10px; padding: @space-2 @space-4;")));
  auto *b3 = new QLabel(QStringLiteral(" ERROR "), labelGroup);
  b3->setStyleSheet(
      CommonUi::themedQss(QStringLiteral("background: @danger; color: @text; border-radius: @radius-xs; "
                                         "font-weight: bold; font-size: 10px; padding: @space-2 @space-4;")));
  badgeRow->addWidget(b1);
  badgeRow->addWidget(b2);
  badgeRow->addWidget(b3);
  badgeRow->addStretch(1);
  labelLayout->addLayout(badgeRow);

  auto *checkableGroup = new QGroupBox(QStringLiteral("Checkable Group Container"), labelGroup);
  checkableGroup->setCheckable(true);
  checkableGroup->setChecked(true);
  auto *subCheckLayout = new QVBoxLayout(checkableGroup);
  subCheckLayout->addWidget(
      new QLineEdit(QStringLiteral("Controlled by groupbox checkbox"), checkableGroup));
  labelLayout->addWidget(checkableGroup);

  grid->addWidget(labelGroup, 1, 2);

  // Group 7: Advanced Inputs & Buttons
  auto *advInputGroup = new QGroupBox(QStringLiteral("Advanced Inputs && Buttons"), container);
  auto *advInputLayout = new QVBoxLayout(advInputGroup);

  advInputLayout->addWidget(
      new QCommandLinkButton(QStringLiteral("Command Link Button"),
                             QStringLiteral("Action description text below title"), advInputGroup));

  auto *fontCombo = new QFontComboBox(advInputGroup);
  advInputLayout->addWidget(fontCombo);

  auto *keySeqEdit =
      new QKeySequenceEdit(QKeySequence(QStringLiteral("Ctrl+Shift+X")), advInputGroup);
  advInputLayout->addWidget(keySeqEdit);

  auto *buttonBox = new QDialogButtonBox(
      QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Apply, advInputGroup);
  advInputLayout->addWidget(buttonBox);

  grid->addWidget(advInputGroup, 2, 0);

  // Group 8: Text Display & Browsers
  auto *textGroup = new QGroupBox(QStringLiteral("Text Display && Browsers"), container);
  auto *textLayout = new QVBoxLayout(textGroup);

  auto *textBrowser = new QTextBrowser(textGroup);
  textBrowser->setOpenExternalLinks(true);
  textBrowser->setHtml(QStringLiteral(
      "<b>Rich text</b> supported in <i>QTextBrowser</i>.<br/>"
      "<a href='https://doc.qt.io/qt-6/qdesktopservices.html'>Clickable external links</a><br/>"
      "<ul><li>List item 1</li><li>List item 2</li></ul>"));
  textLayout->addWidget(textBrowser);

  grid->addWidget(textGroup, 2, 1);

  // Prevent group boxes from expanding to fill available height
  grid->setRowStretch(3, 1);

  setWidget(container);
}
