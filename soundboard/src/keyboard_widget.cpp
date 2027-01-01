#include "keyboard_widget.hpp"

#include <common-qt/theme.h>

#include <common-qt/widgets.h>

namespace {
const QList<int> kPadNotes{36, 37, 38, 39, 40, 41, 42, 43};
const QList<int> kKnobControls{86, 87, 89, 90, 110, 111, 116, 117};
const QList<int> kFaderControls{14, 15, 30, 31};
const QSet<int> kBlackSemitones{1, 3, 6, 8, 10};

/// Pad/knob fill for a MIDI control. Every state is a shared palette role, so
/// the instrument drawing follows the app theme instead of a local table.
QColor mappedColour(bool playing, bool toggle, bool mapped, bool hovered = false,
                    bool dark = false) {
  QColor colour;
  if (hovered) {
    colour = CommonUi::themeColor(CommonUi::ColorRole::Error);
  } else if (playing) {
    colour = CommonUi::themeColor(CommonUi::ColorRole::Warning);
    colour.setAlpha(220);
  } else if (toggle) {
    colour = CommonUi::themeColor(CommonUi::ColorRole::Warning);
    colour = colour.darker(dark ? 260 : 210);
    colour.setAlpha(dark ? 205 : 180);
  } else if (mapped) {
    colour = CommonUi::themeColor(CommonUi::ColorRole::Success);
    colour.setAlpha(dark ? 185 : 160);
  } else {
    colour = CommonUi::themeColor(dark ? CommonUi::ColorRole::PressedSurface
                                       : CommonUi::ColorRole::RaisedSurface);
  }
  return colour;
}
} // namespace

KeyboardMapWidget::KeyboardMapWidget(QWidget *parent) : QWidget(parent) {
  setMinimumHeight(370);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
}

void KeyboardMapWidget::setMappings(const QMap<QString, SoundMapping> &mappings,
                                    const QString &toggleMidiKey, const QString &destinationMidiKey,
                                    const QString &activeProfile) {
  mappings_ = mappings;
  toggleMidiKey_ = toggleMidiKey;
  destinationMidiKey_ = destinationMidiKey;
  if (!activeProfile.isEmpty())
    activeProfile_ = activeProfile;
  update();
}

void KeyboardMapWidget::setPlaying(const QSet<QString> &playingKeys) {
  playingKeys_ = playingKeys;
  update();
}

void KeyboardMapWidget::setHoveredKey(const QString &key) {
  if (hoveredKey_ == key)
    return;
  hoveredKey_ = key;
  update();
}

QString KeyboardMapWidget::hoveredKey() const {
  return hoveredKey_;
}

QString KeyboardMapWidget::padMappingKey(int note) const {
  const QString channelNine = QStringLiteral("9_%1").arg(note);
  if (mappings_.contains(channelNine) || isToggleKey(channelNine))
    return channelNine;
  const QString channelZero = QStringLiteral("0_%1").arg(note);
  if (mappings_.contains(channelZero) || isToggleKey(channelZero))
    return channelZero;
  const QString suffix = QStringLiteral("_%1").arg(note);
  for (auto it = mappings_.cbegin(); it != mappings_.cend(); ++it) {
    if (!it.key().startsWith(QStringLiteral("CC_")) && it.key().endsWith(suffix))
      return it.key();
  }
  if (!toggleMidiKey_.startsWith(QStringLiteral("CC_")) && toggleMidiKey_.endsWith(suffix))
    return toggleMidiKey_;
  if (!destinationMidiKey_.startsWith(QStringLiteral("CC_")) &&
      destinationMidiKey_.endsWith(suffix))
    return destinationMidiKey_;
  return channelNine;
}

QString KeyboardMapWidget::controlMappingKey(int control) const {
  const QString defaultKey = QStringLiteral("CC_0_%1").arg(control);
  if (mappings_.contains(defaultKey) || isToggleKey(defaultKey))
    return defaultKey;
  const QString suffix = QStringLiteral("_%1").arg(control);
  for (auto it = mappings_.cbegin(); it != mappings_.cend(); ++it) {
    if (it.key().startsWith(QStringLiteral("CC_")) && it.key().endsWith(suffix))
      return it.key();
  }
  if (toggleMidiKey_.startsWith(QStringLiteral("CC_")) && toggleMidiKey_.endsWith(suffix))
    return toggleMidiKey_;
  if (destinationMidiKey_.startsWith(QStringLiteral("CC_")) && destinationMidiKey_.endsWith(suffix))
    return destinationMidiKey_;
  return defaultKey;
}

bool KeyboardMapWidget::isMapped(const QString &key) const {
  return mappings_.contains(key);
}

bool KeyboardMapWidget::isToggleKey(const QString &key) const {
  return !key.isEmpty() && (key == toggleMidiKey_ || key == destinationMidiKey_);
}

QString KeyboardMapWidget::toggleLabel(const QString &key) const {
  if (!destinationMidiKey_.isEmpty() && key == destinationMidiKey_)
    return QStringLiteral("ROUTING");
  if (!toggleMidiKey_.isEmpty() && key == toggleMidiKey_)
    return QStringLiteral("PLAYBACK");
  return {};
}

QString KeyboardMapWidget::mappingLabel(const QString &key) const {
  const auto found = mappings_.constFind(key);
  if (found == mappings_.cend())
    return {};
  if (!found->alias.trimmed().isEmpty())
    return found->alias.trimmed();
  return QFileInfo(found->filePath).completeBaseName();
}

QRectF KeyboardMapWidget::controlArea() const {
  const QRectF area = QRectF(rect()).adjusted(12, 10, -12, -10);
  return {area.left(), area.top() + 25, area.width(), 75};
}

QRectF KeyboardMapWidget::padArea() const {
  const QRectF controls = controlArea();
  return {controls.left(), controls.bottom() + 10, controls.width(), 55};
}

QRectF KeyboardMapWidget::keyboardArea() const {
  const QRectF pads = padArea();
  const QRectF area = QRectF(rect()).adjusted(12, 10, -12, -10);
  return {area.left(), pads.bottom() + 15, area.width(),
          std::max(160.0, area.bottom() - pads.bottom() - 15)};
}

QMap<int, QRectF> KeyboardMapWidget::whiteKeyRects() const {
  QList<int> whiteNotes;
  for (int note = kFirstNote; note < kFirstNote + kKeyCount; ++note) {
    if (!kBlackSemitones.contains(note % 12))
      whiteNotes.append(note);
  }
  QMap<int, QRectF> rectangles;
  const QRectF area = keyboardArea();
  const qreal width = area.width() / whiteNotes.size();
  for (int index = 0; index < whiteNotes.size(); ++index)
    rectangles.insert(whiteNotes.at(index),
                      {area.left() + index * width, area.top(), width, area.height()});
  return rectangles;
}

QMap<int, QRectF> KeyboardMapWidget::blackKeyRects(const QMap<int, QRectF> &whiteRects) const {
  QMap<int, QRectF> rectangles;
  if (whiteRects.isEmpty())
    return rectangles;
  const QRectF area = keyboardArea();
  const qreal width = whiteRects.first().width() * 0.62;
  for (int note = kFirstNote; note < kFirstNote + kKeyCount; ++note) {
    if (!kBlackSemitones.contains(note % 12) || !whiteRects.contains(note - 1))
      continue;
    const QRectF previous = whiteRects.value(note - 1);
    rectangles.insert(note,
                      {previous.right() - width / 2, area.top(), width, area.height() * 0.59});
  }
  return rectangles;
}

void KeyboardMapWidget::mousePressEvent(QMouseEvent *event) {
  if (event->button() != Qt::LeftButton) {
    QWidget::mousePressEvent(event);
    return;
  }
  const QPointF position = event->position();
  const QRectF controls = controlArea();
  const QRectF mainArea(controls.left(), controls.top(), controls.width() * 0.18,
                        controls.height());
  if (mainArea.contains(position)) {
    emit controlClicked(kControlChannel, 118, 127);
    return;
  }

  const QRectF knobs(mainArea.right() + 5, controls.top(), controls.width() * 0.52,
                     controls.height());
  const qreal knobWidth = knobs.width() / 4;
  const qreal knobHeight = knobs.height() / 2;
  for (int index = 0; index < kKnobControls.size(); ++index) {
    const QRectF hit(knobs.left() + (index % 4) * knobWidth, knobs.top() + (index / 4) * knobHeight,
                     knobWidth, knobHeight);
    if (hit.contains(position)) {
      emit controlClicked(kControlChannel, kKnobControls.at(index), 127);
      return;
    }
  }
  const QRectF faders(knobs.right(), controls.top(), controls.width() * 0.30, controls.height());
  const qreal faderWidth = faders.width() / 4;
  for (int index = 0; index < kFaderControls.size(); ++index) {
    const QRectF hit(faders.left() + index * faderWidth, faders.top(), faderWidth, faders.height());
    if (hit.contains(position)) {
      emit controlClicked(kControlChannel, kFaderControls.at(index), 127);
      return;
    }
  }

  const QRectF pads = padArea();
  constexpr qreal gap = 7;
  const qreal padWidth = (pads.width() - gap * (kPadNotes.size() - 1)) / kPadNotes.size();
  for (int index = 0; index < kPadNotes.size(); ++index) {
    const QRectF hit(pads.left() + index * (padWidth + gap), pads.top() + 8, padWidth, 39);
    if (hit.contains(position)) {
      const int note = kPadNotes.at(index);
      const QString key = padMappingKey(note);
      emit keyClicked(key.startsWith(QStringLiteral("0_")) ? 0 : kPadChannel, note);
      return;
    }
  }

  const auto whiteRects = whiteKeyRects();
  const auto blackRects = blackKeyRects(whiteRects);
  for (auto it = blackRects.cbegin(); it != blackRects.cend(); ++it) {
    if (it.value().contains(position)) {
      emit keyClicked(kKeyboardChannel, it.key());
      return;
    }
  }
  for (auto it = whiteRects.cbegin(); it != whiteRects.cend(); ++it) {
    if (it.value().contains(position)) {
      emit keyClicked(kKeyboardChannel, it.key());
      return;
    }
  }
}

void KeyboardMapWidget::drawLabel(QPainter &painter, const QRectF &rect, const QString &text,
                                  const QColor &colour) const {
  if (text.isEmpty())
    return;
  painter.setPen(colour);
  painter.setFont(QFont(QStringLiteral("JetBrains Mono"), 8, QFont::Bold));
  const QString elided = painter.fontMetrics().elidedText(
      text, Qt::ElideRight, std::max(1, static_cast<int>(rect.width() - 4)));
  painter.drawText(rect.adjusted(2, 2, -2, -2), Qt::AlignCenter, elided);
}

void KeyboardMapWidget::drawControl(QPainter &painter, const QRectF &rect, const QString &key,
                                    bool knob) const {
  const bool toggle = isToggleKey(key);
  const bool playing = playingKeys_.contains(key);
  const bool hovered = !key.isEmpty() && key == hoveredKey_;
  const QColor colour = mappedColour(playing, toggle, isMapped(key), hovered);
  QRectF labelRect;
  if (knob) {
    const qreal diameter = std::min(rect.width(), rect.height()) * 0.68;
    const QRectF knobRect(rect.center().x() - diameter / 2, rect.top() + 2, diameter, diameter);
    painter.setBrush(colour);
    painter.setPen(QPen(CommonUi::themeColor(CommonUi::ColorRole::PressedSurface), 1));
    painter.drawEllipse(knobRect);
    painter.setPen(QPen(CommonUi::themeColor(CommonUi::ColorRole::PrimaryText), 2));
    painter.drawLine(knobRect.center(), QPointF(knobRect.center().x(), knobRect.top() + 2));
    labelRect = {rect.left(), knobRect.bottom(), rect.width(), 16};
  } else {
    const QRectF slot(rect.center().x() - 3, rect.top() + 5, 6, rect.height() - 25);
    painter.setPen(Qt::NoPen);
    painter.setBrush(CommonUi::themeColor(CommonUi::ColorRole::PressedSurface));
    painter.drawRoundedRect(slot, 3, 3);
    const QRectF thumb(rect.center().x() - rect.width() * 0.325, rect.center().y() - 8,
                       rect.width() * 0.65, 16);
    painter.setBrush(colour);
    painter.setPen(QPen(CommonUi::themeColor(CommonUi::ColorRole::PressedSurface), 1));
    painter.drawRoundedRect(thumb, 3, 3);
    labelRect = {rect.left(), slot.bottom(), rect.width(), 18};
  }
  drawLabel(painter, labelRect, toggle ? toggleLabel(key) : mappingLabel(key),
            toggle ? CommonUi::themeColor(CommonUi::ColorRole::SecondaryText)
                   : CommonUi::themeColor(CommonUi::ColorRole::PrimaryText));
}

void KeyboardMapWidget::paintEvent(QPaintEvent *) {
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing);
  const QRectF whole = QRectF(rect()).adjusted(12, 10, -12, -10);
  painter.setPen(CommonUi::themeColor(CommonUi::ColorRole::PrimaryText));
  painter.setFont(QFont(QStringLiteral("JetBrains Mono"), 9, QFont::Bold));
  painter.drawText(QRectF(whole.left(), whole.top(), whole.width(), 20),
                   Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Arturia MiniLab 3"));

  const QRectF controls = controlArea();
  const QRectF mainArea(controls.left(), controls.top(), controls.width() * 0.18,
                        controls.height());
  const QRectF screen = mainArea.adjusted(4, 2, -4, -45);
  painter.setBrush(CommonUi::themeColor(CommonUi::ColorRole::PressedSurface));
  painter.setPen(CommonUi::themeColor(CommonUi::ColorRole::BorderSubtle));
  painter.drawRoundedRect(screen, 3, 3);
  drawLabel(painter, screen, activeProfile_, CommonUi::themeColor(CommonUi::ColorRole::Info));
  const QRectF mainKnob(mainArea.center().x() - 12, screen.bottom() + 6, 24, 24);
  painter.setBrush(CommonUi::themeColor(CommonUi::ColorRole::RaisedSurface));
  painter.drawEllipse(mainKnob);

  const QRectF knobs(mainArea.right() + 5, controls.top(), controls.width() * 0.52,
                     controls.height());
  const qreal knobWidth = knobs.width() / 4;
  const qreal knobHeight = knobs.height() / 2;
  for (int index = 0; index < kKnobControls.size(); ++index)
    drawControl(painter,
                QRectF(knobs.left() + (index % 4) * knobWidth,
                       knobs.top() + (index / 4) * knobHeight, knobWidth, knobHeight)
                    .adjusted(4, 4, -4, -4),
                controlMappingKey(kKnobControls.at(index)), true);
  const QRectF faders(knobs.right(), controls.top(), controls.width() * 0.30, controls.height());
  for (int index = 0; index < kFaderControls.size(); ++index)
    drawControl(painter,
                QRectF(faders.left() + index * faders.width() / 4, faders.top(), faders.width() / 4,
                       faders.height())
                    .adjusted(6, 4, -6, -4),
                controlMappingKey(kFaderControls.at(index)), false);

  const QRectF pads = padArea();
  constexpr qreal gap = 7;
  const qreal padWidth = (pads.width() - gap * (kPadNotes.size() - 1)) / kPadNotes.size();
  for (int index = 0; index < kPadNotes.size(); ++index) {
    const QString key = padMappingKey(kPadNotes.at(index));
    const bool toggle = isToggleKey(key);
    const bool hovered = !key.isEmpty() && key == hoveredKey_;
    const QColor fill = mappedColour(playingKeys_.contains(key), toggle, isMapped(key), hovered);
    const QRectF pad(pads.left() + index * (padWidth + gap), pads.top() + 8, padWidth, 39);
    painter.setPen(CommonUi::themeColor(CommonUi::ColorRole::BorderSubtle));
    painter.setBrush(fill);
    painter.drawRoundedRect(pad, 5, 5);
    drawLabel(painter, pad, toggle ? toggleLabel(key) : mappingLabel(key),
              hovered ? CommonUi::contrastTextColor(fill)
                      : (toggle ? CommonUi::themeColor(CommonUi::ColorRole::SecondaryText)
                                : CommonUi::themeColor(CommonUi::ColorRole::PrimaryText)));
  }

  const auto whiteRects = whiteKeyRects();
  for (auto it = whiteRects.cbegin(); it != whiteRects.cend(); ++it) {
    const QString key = QStringLiteral("0_%1").arg(it.key());
    const bool toggle = isToggleKey(key);
    const bool mapped = isMapped(key);
    const bool playing = playingKeys_.contains(key);
    const bool hovered = !key.isEmpty() && key == hoveredKey_;
    const QColor fill = mapped || toggle || playing || hovered
                            ? mappedColour(playing, toggle, mapped, hovered)
                            : CommonUi::themeColor(CommonUi::ColorRole::PrimaryText);
    painter.setPen(CommonUi::themeColor(CommonUi::ColorRole::BorderSubtle));
    // An unmapped white key stays light like the physical key, in the
    // theme's warm off-white instead of a grey that fights the palette.
    painter.setBrush(fill);
    painter.drawRect(it.value());
    drawLabel(painter, it.value(),
              toggle ? toggleLabel(key) : mappingLabel(key),
              hovered ? CommonUi::contrastTextColor(fill)
                      : (toggle ? CommonUi::themeColor(CommonUi::ColorRole::SecondaryText)
                                : (mapped ? CommonUi::themeColor(CommonUi::ColorRole::PrimaryText)
                                          : CommonUi::themeColor(CommonUi::ColorRole::TextOnAccent))));
  }
  const auto blackRects = blackKeyRects(whiteRects);
  for (auto it = blackRects.cbegin(); it != blackRects.cend(); ++it) {
    const QString key = QStringLiteral("0_%1").arg(it.key());
    const bool toggle = isToggleKey(key);
    const bool hovered = !key.isEmpty() && key == hoveredKey_;
    const QColor fill =
        mappedColour(playingKeys_.contains(key), toggle, isMapped(key), hovered, true);
    painter.setPen(CommonUi::themeColor(CommonUi::ColorRole::PressedSurface));
    painter.setBrush(fill);
    painter.drawRoundedRect(it.value(), 2, 2);
    drawLabel(painter, it.value(),
              toggle ? toggleLabel(key) : mappingLabel(key),
              hovered ? CommonUi::contrastTextColor(fill)
                      : CommonUi::themeColor(CommonUi::ColorRole::PrimaryText));
  }
}