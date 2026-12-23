// Owns the lifetimes and paint state of widget and tree branch animations.
#include "style_private.h"

#include "common-qt/design_tokens.h"

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QComboBox>
#include <QEasingCurve>
#include <QHash>
#include <QLineEdit>
#include <QPointer>
#include <QScrollBar>
#include <QTreeView>
#include <QSet>
#include <QTabBar>
#include <QVariantAnimation>

#include <algorithm>
#include <array>

namespace CommonUi {
namespace StylePrivate {

namespace {

constexpr int kFrameCount = 3;

// These properties repaint their controls; the geometry subset also invalidates
// size hints.
constexpr std::array kContractProperties = {
    StyleProperties::Variant,
    StyleProperties::SmallButton,
    StyleProperties::Validation,
    StyleProperties::SegmentPosition,
    StyleProperties::SegmentToggleColor,
    StyleProperties::ResizeGripBottom,
    StyleProperties::SplitterLeft,
    StyleProperties::SplitterRight,
    StyleProperties::SplitterTop,
    StyleProperties::SplitterBottom,
    StyleProperties::Compact,
    StyleProperties::TextRole,
    StyleProperties::FontScale,
    StyleProperties::Bold,
    StyleProperties::Mono,
    StyleProperties::Italic,
    StyleProperties::Fill,
    StyleProperties::Border,
    StyleProperties::Ink,
    StyleProperties::TextAlign,
    StyleProperties::Radius,
    StyleProperties::BorderWidth,
    StyleProperties::TightTextInset,
    StyleProperties::Borderless,
    StyleProperties::PaneHorizontalInset,
};

constexpr std::array kGeometryProperties = {
    StyleProperties::Variant,
    StyleProperties::SmallButton,
    StyleProperties::Compact,
    StyleProperties::FontScale,
    StyleProperties::TightTextInset,
    StyleProperties::PaneHorizontalInset,
};

template <std::size_t Size>
bool containsProperty(const std::array<const char *, Size> &properties, const QByteArray &name) {
  return std::ranges::any_of(properties, [&name](const char *property) {
    return name == property;
  });
}

int frameIndex(Frame frame) { return static_cast<int>(frame); }

/// Leaked on purpose: animations are also torn down by widget destruction, and
/// a function-local static QObject here would outlive QCoreApplication and run
/// its teardown after the event dispatcher is gone.
class FrameStore {
public:
  static FrameStore &instance() {
    static FrameStore *store = new FrameStore;
    return *store;
  }

  qreal value(const QWidget *widget, Frame frame, qreal fallback) const {
    const auto it = m_values.constFind(widget);
    if (it == m_values.cend()) {
      return fallback;
    }
    return it->at(frameIndex(frame));
  }

  bool isAnimating(const QWidget *widget, Frame frame) const {
    const auto it = m_animations.constFind(widget);
    if (it == m_animations.cend()) {
      return false;
    }
    const auto slot = it->constFind(frameIndex(frame));
    return slot != it->cend() && slot.value() && slot.value()->state() == QAbstractAnimation::Running;
  }

  void animate(QWidget *widget, Frame frame, qreal target, int durationMs) {
    if (!widget) {
      return;
    }
    watch(widget);
    std::array<qreal, kFrameCount> &values = m_values[widget];
    if (const auto it = m_animations.constFind(widget); it != m_animations.cend()) {
      if (const auto previous = it->value(frameIndex(frame))) {
        previous->stop();
      }
      removeAnimation(widget, frame);
    }
    if (!widget->isVisible() || durationMs <= 0 || qFuzzyCompare(values[frameIndex(frame)], target)) {
      values[frameIndex(frame)] = target;
      widget->update();
      return;
    }

    auto *animation = new QVariantAnimation(widget);
    m_animations[widget].insert(frameIndex(frame), animation);
    animation->setStartValue(values[frameIndex(frame)]);
    animation->setEndValue(target);
    animation->setDuration(durationMs);
    animation->setEasingCurve(QEasingCurve::OutCubic);
    QObject::connect(animation, &QVariantAnimation::valueChanged, widget,
                     [this, widget, frame](const QVariant &value) {
                       m_values[widget][frameIndex(frame)] = value.toReal();
                       widget->update();
                     });
    QObject::connect(animation, &QVariantAnimation::finished, widget,
                     [this, widget, frame]() { removeAnimation(widget, frame); });
    animation->start(QAbstractAnimation::DeleteWhenStopped);
  }

  /// Records `value` without starting an animation or scheduling a repaint:
  /// the caller is a painter that has already decided what the frame holds.
  void settle(QWidget *widget, Frame frame, qreal value) {
    if (!widget) {
      return;
    }
    watch(widget);
    m_values[widget][frameIndex(frame)] = value;
  }

  void forget(QWidget *widget) {
    if (!widget) {
      return;
    }
    m_values.remove(widget);
    const auto animations = m_animations.take(widget);
    for (const QPointer<QVariantAnimation> &animation : animations) {
      if (animation) {
        animation->stop();
      }
    }
  }

private:
  void removeAnimation(QWidget *widget, Frame frame) {
    auto it = m_animations.find(widget);
    if (it == m_animations.end()) {
      return;
    }
    it->remove(frameIndex(frame));
    if (it->isEmpty()) {
      m_animations.erase(it);
    }
  }

  void watch(QWidget *widget) {
    if (m_watched.contains(widget)) {
      return;
    }
    m_watched.insert(widget);
    QObject::connect(widget, &QObject::destroyed, [this, widget]() {
      m_values.remove(widget);
      m_animations.remove(widget);
      m_watched.remove(widget);
    });
  }

  QHash<const QWidget *, std::array<qreal, kFrameCount>> m_values;
  QHash<const QWidget *, QHash<int, QPointer<QVariantAnimation>>> m_animations;
  QSet<const QWidget *> m_watched;
};

bool g_keyboardFocusModality = false;

/// One expand/collapse animation per view: a pointer can only open one row at a
/// time, and the row that is animating is the only one whose expander needs a
/// partial rotation.
struct BranchAnimation {
  int rowTop = -1;
  QPointer<QVariantAnimation> animation;
};

class BranchStore {
public:
  static BranchStore &instance() {
    static BranchStore *store = new BranchStore;
    return *store;
  }

  qreal angle(const QWidget *view, int rowTop, bool expanded) {
    const qreal resting = expanded ? 90.0 : 0.0;
    const auto it = m_current.constFind(view);
    if (it == m_current.cend() || it->rowTop != rowTop || !it->animation) {
      return resting;
    }
    return it->animation->currentValue().toReal();
  }

  void start(QTreeView *view, int rowTop, bool expanded) {
    if (!view) {
      return;
    }
    const qreal from = angle(view, rowTop, !expanded);
    const qreal to = expanded ? 90.0 : 0.0;
    const auto previous = m_current.value(view).animation;
    if (previous) {
      previous->stop();
      previous->deleteLater();
    }
    BranchAnimation entry;
    entry.rowTop = rowTop;
    auto *animation = new QVariantAnimation(view);
    entry.animation = animation;
    m_current.insert(view, entry);

    animation->setStartValue(from);
    animation->setEndValue(to);
    animation->setDuration(DesignTokens::Motion::DurationBranchMs);
    animation->setEasingCurve(QEasingCurve::OutCubic);
    QObject::connect(animation, &QVariantAnimation::valueChanged, view,
                     [view]() { view->viewport()->update(); });
    QObject::connect(animation, &QVariantAnimation::finished, view,
                     [this, view]() { forget(view); });
    animation->start(QAbstractAnimation::DeleteWhenStopped);
  }

  void forget(const QWidget *view) {
    const auto it = m_current.find(view);
    if (it != m_current.end()) {
      if (it->animation) {
        it->animation->stop();
        it->animation->deleteLater();
      }
      m_current.erase(it);
    }
  }

  QHash<const QWidget *, BranchAnimation> m_current;
};

}

qreal branchChevronAngle(const QWidget *view, int rowTop, bool expanded) {
  if (!view) {
    return expanded ? 90.0 : 0.0;
  }
  return BranchStore::instance().angle(view, rowTop, expanded);
}

void installBranchAnimation(QTreeView *view) {
  if (!view || view->property(CommonUi::StyleProperties::BranchAnimation).toBool()) {
    return;
  }
  view->setProperty(CommonUi::StyleProperties::BranchAnimation, true);
  QObject::connect(view, &QObject::destroyed, [view]() { BranchStore::instance().forget(view); });
  // The expander turns for the row the view expanded. Its branch cell starts at
  // the row's left edge and spans one indentation, which is where the paint
  // pass asks for the rotation again.
  const auto start = [](QTreeView *tree, const QModelIndex &index, bool expanded) {
    if (!index.isValid()) {
      return;
    }
    const QRect row = tree->visualRect(index);
    BranchStore::instance().start(tree, row.top(), expanded);
    tree->viewport()->update();
  };
  QObject::connect(view, &QTreeView::expanded, view,
                   [start, view](const QModelIndex &index) { start(view, index, true); });
  QObject::connect(view, &QTreeView::collapsed, view,
                   [start, view](const QModelIndex &index) { start(view, index, false); });
}

qreal frameValue(const QWidget *widget, Frame frame, qreal fallback) {
  return FrameStore::instance().value(widget, frame, fallback);
}

bool isAnimating(const QWidget *widget, Frame frame) {
  return FrameStore::instance().isAnimating(widget, frame);
}

qreal checkProgress(const QWidget *widget, bool checked) {
  const qreal target = checked ? 1.0 : 0.0;
  FrameStore &store = FrameStore::instance();
  const qreal value = store.value(widget, Frame::Check, target);
  if (qFuzzyCompare(value, target) || store.isAnimating(widget, Frame::Check)) {
    return value;
  }
  // The mark is drawn at the toggled animation's progress, and only the toggled
  // signal starts that animation. A check state set under QSignalBlocker - the
  // usual way an app pushes a model value into a check box - never reaches that
  // handler, so a checked box kept painting the selection fill with the mark
  // still at 0 progress: a ticked box that shows no tick.
  store.settle(const_cast<QWidget *>(widget), Frame::Check, target);
  return target;
}

void animateFrame(QWidget *widget, Frame frame, qreal target, int durationMs) {
  FrameStore::instance().animate(widget, frame, target, durationMs);
}

void forgetFrames(QWidget *widget) { FrameStore::instance().forget(widget); }

bool keyboardFocusModality() { return g_keyboardFocusModality; }

void setKeyboardFocusModality(bool keyboard) { g_keyboardFocusModality = keyboard; }

QWidget *styleControlFor(QObject *object) {
  auto *widget = qobject_cast<QWidget *>(object);
  if (!widget) {
    return nullptr;
  }
  // A combo box and a spin box own an internal QLineEdit; the panel the user
  // hovers is the container, not the editor.
  if (auto *edit = qobject_cast<QLineEdit *>(widget)) {
    if (auto *parent = qobject_cast<QComboBox *>(edit->parentWidget())) {
      return parent;
    }
    if (auto *parent = qobject_cast<QAbstractSpinBox *>(edit->parentWidget())) {
      return parent;
    }
  }
  for (QWidget *current = widget; current; current = current->parentWidget()) {
    if (isAnimatedControl(current)) {
      return current;
    }
  }
  return nullptr;
}

bool isAnimatedControl(const QWidget *widget) {
  return widget && (qobject_cast<const QAbstractButton *>(widget)
                    || qobject_cast<const QLineEdit *>(widget)
                    || qobject_cast<const QComboBox *>(widget)
                    || qobject_cast<const QAbstractSpinBox *>(widget)
                    || qobject_cast<const QScrollBar *>(widget)
                    || qobject_cast<const QTabBar *>(widget));
}

bool isContractProperty(const QByteArray &name) {
  return containsProperty(kContractProperties, name);
}

bool isGeometryProperty(const QByteArray &name) {
  return containsProperty(kGeometryProperties, name);
}

}
}
