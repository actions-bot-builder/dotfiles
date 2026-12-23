// Manual visual pass for the shared style. It links no common-qt library and
// loads the style through QStyleFactory, so what it shows is exactly what a
// PySide6 app gets from `qcommonuistyle.so`. The one common-qt header it uses is
// the header-only property contract. Run it with QT_PLUGIN_PATH set to the build
// tree's plugins directory (or with the plugin installed system-wide).

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QPlainTextEdit>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSlider>
#include <QSpinBox>
#include <QToolButton>
#include <QStyleFactory>
#include <QTabWidget>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWidget>

#include <common-qt/style_contract.h>

namespace {

// The gallery links no common-qt library, so it spells the plugin's variant
// names out the way a Python consumer does. Keeping them in a constexpr array
// avoids a throwing static QStringList at startup.
constexpr const char *kVariantNames[] = {
    "primary", "success", "danger", "warning", "muted", "pill", "dashedAdd",
};

QWidget *section(const QString &title, QWidget *body) {
  auto *box = new QGroupBox(title);
  auto *layout = new QVBoxLayout(box);
  layout->setContentsMargins(12, 16, 12, 12);
  layout->setSpacing(8);
  layout->addWidget(body);
  return box;
}

QWidget *buttonRow() {
  auto *row = new QWidget;
  auto *layout = new QHBoxLayout(row);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(8);
  auto *defaultButton = new QPushButton(QStringLiteral("default"), row);
  layout->addWidget(defaultButton);
  for (const char *variantName : kVariantNames) {
    const QString variant = QString::fromLatin1(variantName);
    auto *button = new QPushButton(variant, row);
    button->setProperty(CommonUi::StyleProperties::Variant, variant);
    layout->addWidget(button);
  }
  auto *disabled = new QPushButton(QStringLiteral("disabled"), row);
  disabled->setEnabled(false);
  layout->addWidget(disabled);

  auto *small = new QPushButton(QStringLiteral("small"), row);
  small->setProperty(CommonUi::StyleProperties::SmallButton, true);
  layout->addWidget(small);
  layout->addStretch(1);
  return row;
}

QWidget *segmentRow() {
  auto *row = new QWidget;
  auto *layout = new QHBoxLayout(row);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);
  const QStringList names{QStringLiteral("List"), QStringLiteral("Grid"), QStringLiteral("Detail")};
  constexpr CommonUi::SegmentPosition positions[] = {
      CommonUi::SegmentPosition::First,
      CommonUi::SegmentPosition::Middle,
      CommonUi::SegmentPosition::Last,
  };
  for (int i = 0; i < names.size(); ++i) {
    auto *button = new QPushButton(names.at(i), row);
    button->setCheckable(true);
    button->setChecked(i == 0);
    button->setProperty(CommonUi::StyleProperties::SegmentPosition,
                        static_cast<int>(positions[i]));
    if (i == 0) {
      button->setProperty(CommonUi::StyleProperties::SegmentToggleColor,
                          QColor(QStringLiteral("#3fa7d6")));
    }
    layout->addWidget(button);
  }
  layout->addStretch(1);
  return row;
}

QWidget *editorColumn() {
  auto *form = new QWidget;
  auto *layout = new QFormLayout(form);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(8);

  layout->addRow(QStringLiteral("Text"), new QLineEdit(QStringLiteral("mymedia")));
  auto *invalid = new QLineEdit(QStringLiteral("/missing/path"));
  // The gallery links no common-qt library, so it sets the property the helper
  // would set.
  invalid->setProperty(CommonUi::StyleProperties::Validation, true);
  layout->addRow(QStringLiteral("Validation"), invalid);

  auto *combo = new QComboBox;
  combo->addItems({QStringLiteral("Inline"), QStringLiteral("External")});
  layout->addRow(QStringLiteral("Combo"), combo);

  auto *spin = new QSpinBox;
  spin->setRange(0, 500);
  spin->setValue(24);
  layout->addRow(QStringLiteral("Spin"), spin);

  auto *dspin = new QDoubleSpinBox;
  dspin->setValue(1.5);
  layout->addRow(QStringLiteral("Double"), dspin);

  layout->addRow(QStringLiteral("Notes"),
                 new QPlainTextEdit(QStringLiteral("Borderless editors with a clipped accent "
                                                   "underline on focus.")));
  return form;
}

QWidget *controlColumn() {
  auto *column = new QWidget;
  auto *layout = new QVBoxLayout(column);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(6);

  auto *checked = new QCheckBox(QStringLiteral("Checked"));
  checked->setChecked(true);
  layout->addWidget(checked);
  auto *partial = new QCheckBox(QStringLiteral("Partial"));
  partial->setTristate(true);
  partial->setCheckState(Qt::PartiallyChecked);
  layout->addWidget(partial);
  auto *radio = new QRadioButton(QStringLiteral("Radio"));
  radio->setChecked(true);
  layout->addWidget(radio);
  return column;
}

QWidget *rangeRow() {
  auto *row = new QWidget;
  auto *layout = new QHBoxLayout(row);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(12);

  auto *slider = new QSlider(Qt::Horizontal, row);
  slider->setRange(0, 100);
  slider->setValue(40);
  layout->addWidget(slider, 1);

  auto *progress = new QProgressBar(row);
  progress->setRange(0, 100);
  progress->setValue(40);
  layout->addWidget(progress, 1);

  auto *tool = new QToolButton(row);
  tool->setText(QStringLiteral("Tool"));
  layout->addWidget(tool);
  return row;
}

/// A panel, a flat surface and a pane that butts a splitter handle: the three
/// structural variants a page or a split layout is built from.
QWidget *surfaceRow() {
  auto *row = new QWidget;
  auto *layout = new QHBoxLayout(row);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(8);

  auto *panel = new QLabel(QStringLiteral("panel"));
  panel->setProperty(CommonUi::StyleProperties::Variant, QStringLiteral("panel"));
  panel->setAlignment(Qt::AlignCenter);
  panel->setMinimumHeight(64);
  layout->addWidget(panel, 1);

  auto *flat = new QLabel(QStringLiteral("flat"));
  flat->setProperty(CommonUi::StyleProperties::Variant, QStringLiteral("flat"));
  flat->setAlignment(Qt::AlignCenter);
  flat->setMinimumHeight(64);
  layout->addWidget(flat, 1);

  // The left corner stays rounded and the right one is squared, as it would be
  // beside a GripSplitter handle.
  auto *pane = new QLabel(QStringLiteral("pane beside a handle"));
  pane->setProperty(CommonUi::StyleProperties::Variant, QStringLiteral("panel"));
  pane->setProperty(CommonUi::StyleProperties::SplitterRight, true);
  pane->setAlignment(Qt::AlignCenter);
  pane->setMinimumHeight(64);
  layout->addWidget(pane, 2);
  return row;
}

QWidget *tabs() {
  auto *tabs = new QTabWidget;
  auto *tree = new QTreeWidget;
  tree->setHeaderHidden(true);
  for (const QString &show : {QStringLiteral("Example Series B"), QStringLiteral("Example Series A")}) {
    auto *item = new QTreeWidgetItem(tree, {show});
    new QTreeWidgetItem(item, {QStringLiteral("Season 1")});
  }
  tree->expandAll();
  auto *list = new QListWidget;
  list->addItems({QStringLiteral("First"), QStringLiteral("Second"), QStringLiteral("Third")});
  tabs->addTab(tree, QStringLiteral("Tree"));
  tabs->addTab(list, QStringLiteral("List"));
  return tabs;
}

QWidget *menuButton(QWidget *parent) {
  auto *button = new QPushButton(QStringLiteral("Open menu"), parent);
  auto *menu = new QMenu(button);
  menu->addAction(QStringLiteral("Rename"));
  menu->addAction(QStringLiteral("Remove"));
  menu->addSeparator();
  menu->addAction(QStringLiteral("Open folder"));
  button->setMenu(menu);
  return button;
}

} // namespace

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  app.setApplicationName(QStringLiteral("commonui_gallery"));
  app.setProperty("_commonUiThemedApplicationWindows", true);

  QStyle *style = QStyleFactory::create(QStringLiteral("commonui"));
  if (!style) {
    qCritical("qcommonuistyle not found; set QT_PLUGIN_PATH to the plugin directory");
    return 1;
  }
  QApplication::setStyle(style);

  QWidget window;
  window.setProperty("_commonUiClientWindowChromeRequested", true);
  window.setWindowTitle(QStringLiteral("commonui gallery"));
  auto *outer = new QVBoxLayout(&window);
  outer->setContentsMargins(0, 0, 0, 0);

  auto *scroll = new QScrollArea;
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  auto *content = new QWidget;
  auto *layout = new QVBoxLayout(content);
  layout->setContentsMargins(16, 16, 16, 16);
  layout->setSpacing(12);
  layout->addWidget(section(QStringLiteral("Buttons"), buttonRow()));
  layout->addWidget(section(QStringLiteral("Segments"), segmentRow()));
  layout->addWidget(section(QStringLiteral("Editors"), editorColumn()));
  layout->addWidget(section(QStringLiteral("Controls"), controlColumn()));
  layout->addWidget(section(QStringLiteral("Surfaces"), surfaceRow()));
  layout->addWidget(section(QStringLiteral("Ranges"), rangeRow()));
  layout->addWidget(section(QStringLiteral("Views"), tabs()));
  layout->addWidget(menuButton(content));
  layout->addStretch(1);
  scroll->setWidget(content);
  outer->addWidget(scroll);

  window.resize(900, 720);
  window.show();
  return app.exec();
}
