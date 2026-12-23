#include "ab_repeat_widget.h"
#include <common-qt/ui.h>


AbRepeatWidget::AbRepeatWidget(CommonUi::AudioEngine *engine, QWidget *parent)
    : QWidget(parent), m_engine(engine) {
  setupUi();
  connect(m_engine, &CommonUi::AudioEngine::loopPointsChanged, this, &AbRepeatWidget::updateVisuals);
  connect(m_engine, &CommonUi::AudioEngine::repeatModeChanged, this, &AbRepeatWidget::updateVisuals);
  updateVisuals();
}

void AbRepeatWidget::setupUi() {
  auto *layout = new QHBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(8);

  m_abBtn = new CommonUi::SmallButton("A-B", this);
  m_abBtn->setObjectName(QStringLiteral("abButton"));
  m_abBtn->setProperty(CommonUi::StyleProperties::Borderless, true);
  m_abBtn->setCheckable(true);
  m_abBtn->setCursor(Qt::PointingHandCursor);
  m_abBtn->setFixedWidth(46);
  m_abBtn->setToolTip("A-B Loop (Click 1: Set A, Click 2: Set B & Loop, Click 3: Clear)");
  connect(m_abBtn, &QPushButton::clicked, this, &AbRepeatWidget::onAbClicked);
  layout->addWidget(m_abBtn);

  m_repeatGroup = new CommonUi::ButtonGroup(CommonUi::ButtonSize::S, this);
  m_btnOff = m_repeatGroup->addButton("Off", static_cast<int>(CommonUi::RepeatMode::Off));
  m_btnOff->setProperty(CommonUi::StyleProperties::Borderless, true);
  m_btnOff->setToolTip("Repeat: Off");
  m_btnOne = m_repeatGroup->addButton("1", static_cast<int>(CommonUi::RepeatMode::One));
  m_btnOne->setProperty(CommonUi::StyleProperties::Borderless, true);
  m_btnOne->setToolTip("Repeat: One Song");
  m_btnAll = m_repeatGroup->addButton("All", static_cast<int>(CommonUi::RepeatMode::All));
  m_btnAll->setProperty(CommonUi::StyleProperties::Borderless, true);
  m_btnAll->setToolTip("Repeat: All Songs");

  connect(m_repeatGroup, &CommonUi::ButtonGroup::buttonClicked, this, [this](int id) {
    if (m_engine) {
      m_engine->setRepeatMode(static_cast<CommonUi::RepeatMode>(id));
    }
  });

  layout->addWidget(m_repeatGroup);
}

void AbRepeatWidget::onAbClicked() {
  if (!m_engine) {
    return;
  }
  m_engine->toggleLoopAt(m_engine->positionMs());
}

void AbRepeatWidget::updateVisuals() {
  if (!m_engine) {
    return;
  }

  if (!m_engine->hasLoopA()) {
    m_abBtn->setText("A-B");
    m_abBtn->setChecked(false);
    CommonUi::clearStyleVariant(m_abBtn);
  } else if (!m_engine->hasLoopB()) {
    m_abBtn->setText("A-");
    m_abBtn->setChecked(true);
    CommonUi::setStyleVariant(m_abBtn, CommonUi::StyleVariant::Accent);
  } else {
    m_abBtn->setText("A-B");
    m_abBtn->setChecked(true);
    CommonUi::setStyleVariant(m_abBtn, CommonUi::StyleVariant::Success);
  }

  const CommonUi::RepeatMode rep = m_engine->repeatMode();
  m_repeatGroup->setCheckedId(static_cast<int>(rep));
}
