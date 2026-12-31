#include "components/component_catalog.h"

#include <common-qt/app_ui_scale.h>
#include <common-qt/button_group.h>
#include <common-qt/code.h>
#include <common-qt/core.h>
#include <common-qt/equalizer_button.h>
#include <common-qt/filter_pill_bar.h>
#include <common-qt/footer_panel.h>
#include <common-qt/inset_panel.h>
#include <common-qt/panel.h>
#include <common-qt/path_list_editor.h>
#include <common-qt/persisted_splitter.h>
#include <common-qt/persistent_menu.h>
#include <common-qt/splitter.h>
#include <common-qt/media.h>
#include <common-qt/media_header_panel.h>
#include <common-qt/meter_bar.h>
#include <common-qt/score_badge.h>
#include <common-qt/ui.h>

#include <QDir>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLineEdit>
#include <QListWidget>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QStandardPaths>
#include <QStandardItemModel>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QVBoxLayout>

#include <memory>

namespace StyleDebugger {

namespace {

using Build = std::function<QWidget *(QWidget *parent)>;

ComponentSpec row(const char *id, const char *componentClass, const char *label, const char *notes,
                  Build build) {
  return {QString::fromLatin1(id), QString::fromLatin1(componentClass),
          QString::fromLatin1(label), QString::fromLatin1(notes), std::move(build)};
}

// Shared sample data. Each helper is a function-local static so the widgets and
// files it hands out live as long as the gallery does.

QPixmap samplePoster() {
  static const QPixmap poster = [] {
    QPixmap pixmap(160, 220);
    pixmap.fill(QColor(0x4e, 0x4a, 0x6d));
    return pixmap;
  }();
  return poster;
}

QPixmap samplePhoto() {
  static const QPixmap photo = [] {
    QPixmap pixmap(320, 200);
    pixmap.fill(QColor(0x2f, 0x5d, 0x50));
    return pixmap;
  }();
  return photo;
}

const QTemporaryDir &sampleDirectory() {
  static const QTemporaryDir directory = [] {
    QTemporaryDir created;
    for (const QString &name : {QStringLiteral("episode-01.mkv"), QStringLiteral("episode-02.mkv"),
                                QStringLiteral("notes.txt")}) {
      QFile file(created.filePath(name));
      if (file.open(QIODevice::WriteOnly)) {
        file.write("sample\n");
      }
    }
    return created;
  }();
  return directory;
}

QString sampleTextFile() {
  const QString path = sampleDirectory().filePath(QStringLiteral("notes.txt"));
  return path;
}

CommonUi::ApiErrorInfo sampleError() {
  CommonUi::ApiErrorInfo error;
  error.httpStatus = 502;
  error.endpoint = QStringLiteral("/api/v1/library");
  error.method = QStringLiteral("GET");
  error.errorCode = QStringLiteral("bad_gateway");
  error.message = QStringLiteral("The server did not answer in time.");
  return error;
}

QStandardItemModel *sampleModel(int rows, QObject *parent) {
  auto *model = new QStandardItemModel(parent);
  for (int index = 1; index <= rows; ++index) {
    model->appendRow(new QStandardItem(QStringLiteral("Record %1").arg(index)));
  }
  return model;
}

CommonUi::AudioEffects sampleEffects() { return CommonUi::AudioEffects::flat(); }

void useSamplePoster(CommonUi::MediaCard *card) {
  card->setPoster(samplePoster());
}

} // namespace

QVector<ComponentGroup> componentCatalog() {
  QVector<ComponentGroup> groups;

  groups.append({QStringLiteral("Text inputs"), {
    row("compact-line-edit/empty", "CompactLineEdit", "CompactLineEdit · empty",
        "Compact row height with a placeholder only.",
        [](QWidget *parent) {
          auto *edit = new CommonUi::CompactLineEdit(parent);
          edit->setPlaceholderText(QStringLiteral("Compact single-line text"));
          return edit;
        }),
    row("compact-line-edit/filled", "CompactLineEdit", "CompactLineEdit · prefilled",
        "Constructor text and a selection, as after a reload.",
        [](QWidget *parent) {
          auto *edit = new CommonUi::CompactLineEdit(QStringLiteral("Prefilled value"), parent);
          edit->selectAll();
          return edit;
        }),
    row("compact-spin-box/ranged", "CompactSpinBox", "CompactSpinBox · bounded",
        "Integer field with a range and a suffix.",
        [](QWidget *parent) {
          auto *spin = new CommonUi::CompactSpinBox(parent);
          spin->setRange(0, 240);
          spin->setValue(42);
          spin->setSuffix(QStringLiteral(" min"));
          return spin;
        }),
    row("compact-double-spin-box/precise", "CompactDoubleSpinBox", "CompactDoubleSpinBox · decimals",
        "Fractional field with two decimals and a unit suffix.",
        [](QWidget *parent) {
          auto *spin = new CommonUi::CompactDoubleSpinBox(parent);
          spin->setRange(0.0, 2.0);
          spin->setDecimals(2);
          spin->setSingleStep(0.05);
          spin->setValue(1.25);
          spin->setSuffix(QStringLiteral("×"));
          return spin;
        }),
    row("search-line-edit/plain", "SearchLineEdit", "SearchLineEdit · plain",
        "Debounced search field with no extras.",
        [](QWidget *parent) {
          auto *edit = new CommonUi::SearchLineEdit(QStringLiteral("Search…"), parent);
          edit->setDebounceInterval(250);
          return edit;
        }),
    row("inline-label-edit/display", "InlineLabelEdit", "InlineLabelEdit · display then edit",
        "Read-only-looking label that turns into a field when clicked.",
        [](QWidget *parent) {
          auto *edit = new CommonUi::InlineLabelEdit(parent);
          edit->setText(QStringLiteral("Double-click to rename"));
          edit->setPlaceholderText(QStringLiteral("Name"));
          return edit;
        }),
    row("form-field/labelled-hint", "FormField", "FormField · label, control, hint",
        "The shared label + control + help-text stack.",
        [](QWidget *parent) {
          auto *field =
              new CommonUi::FormField(QStringLiteral("Display name"), new QLineEdit(), parent);
          field->setHintText(QStringLiteral("Shown in notifications and the window title."));
          return field;
        }),
    row("path-input-row/text", "PathInputRow", "PathInputRow · text path",
        "Path field with the browse affordance hidden for a plain text value.",
        [](QWidget *parent) {
          auto *input = new CommonUi::PathInputRow(QStringLiteral("Choose a folder"), parent);
          input->setPath(QStringLiteral("/srv/library"));
          input->setPlaceholderText(QStringLiteral("/absolute/path"));
          return input;
        }),
    row("resizable-text-edit/items", "ResizableTextEdit", "ResizableTextEdit · items",
        "Multi-line editor with a drag grip and two configured path entries.",
        [](QWidget *parent) {
          auto *editor = new CommonUi::ResizableTextEdit(QStringLiteral("Paths"),
                                                         QStringLiteral("One path per line"), parent);
          editor->setItems({QStringLiteral("~/Videos"), QStringLiteral("~/Downloads")});
          return editor;
        }),
    row("resizable-text-edit/fixed-height", "ResizableTextEdit", "ResizableTextEdit · fixed",
        "Same editor with the grip hidden: the layout owns the height.",
        [](QWidget *parent) {
          auto *editor = new CommonUi::ResizableTextEdit(QStringLiteral("Notes"), QString(), parent);
          editor->setResizeGripVisible(false);
          editor->setPlaceholderText(QStringLiteral("No grip, layout-controlled height"));
          return editor;
        }),
  }});

  groups.append({QStringLiteral("Search bars"), {
    row("search-bar/plain", "SearchBar", "SearchBar · placeholder only",
        "Bare search input with no grammar, help or history.",
        [](QWidget *parent) {
          auto *bar = new CommonUi::SearchBar(parent);
          bar->setPlaceholderText(QStringLiteral("Search everything…"));
          return bar;
        }),
    row("search-bar/grammar", "SearchBar", "SearchBar · grammar prefixes",
        "Prefix tokens are painted as soft green pills as they are typed.",
        [](QWidget *parent) {
          auto *bar = new CommonUi::SearchBar(parent);
          bar->setPlaceholderText(QStringLiteral("content:remux tag:4k"));
          bar->setGrammarPrefixes({QStringLiteral("content:"), QStringLiteral("tag:"),
                                   QStringLiteral("year:")});
          bar->setText(QStringLiteral("content:remux "));
          return bar;
        }),
    row("search-bar/help", "SearchBar", "SearchBar · help popover",
        "Trailing question button opens an app-supplied help popover.",
        [](QWidget *parent) {
          auto *bar = new CommonUi::SearchBar(parent);
          bar->setPlaceholderText(QStringLiteral("Search with help"));
          bar->setHelpHtml(QStringLiteral("<b>Grammar</b><br>content: tag: year:"));
          return bar;
        }),
    row("search-bar/history", "SearchBar", "SearchBar · history completion",
        "Stored queries become completions, shown on request rather than always.",
        [](QWidget *parent) {
          auto *bar = new CommonUi::SearchBar(parent);
          bar->setPlaceholderText(QStringLiteral("Search recent…"));
          bar->setHistoryCompletionEnabled(true);
          bar->setHistoryEntries({QStringLiteral("remux"), QStringLiteral("tag:4k"),
                                  QStringLiteral("year:1965")});
          return bar;
        }),
    row("search-filter-header/options", "SearchFilterHeader",
        "SearchFilterHeader · search, filters, count",
        "Toolbar combining the debounced field, option checkboxes and a match count.",
        [](QWidget *parent) {
          auto *header = new CommonUi::SearchFilterHeader(parent);
          header->setSearchPlaceholder(QStringLiteral("Filter records…"));
          header->addOptionCheckbox(QStringLiteral("Watched"), false,
                                     QStringLiteral("Only records marked as watched"));
          header->addOptionCheckbox(QStringLiteral("Missing"), false);
          header->setStatusText(QStringLiteral("128 matches"));
          return header;
        }),
    row("filter-pill-bar/counts", "FilterPillBar", "FilterPillBar · pills and badges",
        "Filter pills with a checked state and a count badge.",
        [](QWidget *parent) {
          auto *bar = new CommonUi::FilterPillBar(parent);
          bar->addPill(0, QStringLiteral("All"));
          bar->addPill(1, QStringLiteral("Missing"));
          bar->addPill(2, QStringLiteral("Watched"));
          bar->setPillBadge(1, 12);
          bar->setCheckedId(0);
          return bar;
        }),
    row("find-bar/target", "FindBar", "FindBar · bound to an editor",
        "Small in-editor find bar wired to a text editor.",
        [](QWidget *parent) {
          auto *container = new QWidget(parent);
          auto *layout = new QVBoxLayout(container);
          auto *editor = new QPlainTextEdit(QStringLiteral("Find me\nand me"), container);
          editor->setFixedHeight(70);
          auto *bar = new CommonUi::FindBar(container);
          bar->setTarget(editor);
          layout->addWidget(editor);
          layout->addWidget(bar);
          return container;
        }),
  }});

  groups.append({QStringLiteral("Buttons and chips"), {
    row("button-group/segmented", "ButtonGroup", "ButtonGroup · segmented",
        "Connected buttons sharing one border, one checked.",
        [](QWidget *parent) {
          auto *group = new CommonUi::ButtonGroup(CommonUi::ButtonSize::S, parent);
          group->addButton(QStringLiteral("Day"), 0);
          group->addButton(QStringLiteral("Week"), 1);
          group->addButton(QStringLiteral("Month"), 2);
          group->setCheckedId(1);
          return group;
        }),
    row("small-button/text", "SmallButton", "SmallButton · text",
        "The shared compact button in its default variant.",
        [](QWidget *parent) { return new CommonUi::SmallButton(QStringLiteral("Small"), parent); }),
    row("small-button/icon", "SmallButton", "SmallButton · icon and text",
        "Icon-leading compact button used in toolbars.",
        [](QWidget *parent) {
          return new CommonUi::SmallButton(QIcon::fromTheme(QStringLiteral("document-open")),
                                           QStringLiteral("Open"), parent);
        }),
    row("badge-button/pending", "BadgeButton", "BadgeButton · pending changes",
        "A compact button that marks unapplied changes with a dot.",
        [](QWidget *parent) {
          auto *button = new CommonUi::BadgeButton(QStringLiteral("Changes"), parent);
          button->setChangesPending(true);
          return button;
        }),
    row("confirm-button/two-step", "ConfirmButton", "ConfirmButton · two-step confirm",
        "Destructive action whose first click arms a confirmation.",
        [](QWidget *parent) {
          return new CommonUi::ConfirmButton(QStringLiteral("Delete"),
                                             QStringLiteral("Really delete?"), 4000, parent);
        }),
    row("feedback-button/copied", "FeedbackButton", "FeedbackButton · transient feedback",
        "Button that swaps its label for a short confirmation and resets.",
        [](QWidget *parent) {
          auto *button = new CommonUi::FeedbackButton(QStringLiteral("Copy"),
                                                      QStringLiteral("Copied!"), 1500, parent);
          return button;
        }),
    row("color-swatch-button/opaque", "ColorSwatchButton", "ColorSwatchButton",
        "Color swatch that opens the shared picker.",
        [](QWidget *parent) {
          auto *button = new CommonUi::ColorSwatchButton(QStringLiteral("Accent"), parent);
          button->setColor(QColor(0x6a, 0x9e, 0xd8));
          return button;
        }),
    row("color-swatch-button/alpha", "ColorSwatchButton", "ColorSwatchButton · alpha",
        "Same swatch with an alpha value shown in the label.",
        [](QWidget *parent) {
          auto *button = new CommonUi::ColorSwatchButton(QStringLiteral("Overlay"), parent);
          button->setColor(QColor(0x20, 0x20, 0x20, 160));
          button->setShowAlpha(true);
          button->setShowColorText(true);
          return button;
        }),
    row("color-field/picker", "ColorField", "ColorField",
        "Inline color field with text entry and a picker button.",
        [](QWidget *parent) {
          auto *field = new CommonUi::ColorField(parent);
          field->setColor(QColor(0xd8, 0x9e, 0x6a));
          field->setShowsAlpha(true);
          return field;
        }),
    row("score-badge/values", "ScoreBadge", "ScoreBadge · rating ramp",
        "The same pill for three scores: the fill and ink follow the value.",
        [](QWidget *parent) {
          auto *container = new QWidget(parent);
          auto *layout = new QHBoxLayout(container);
          for (const double score : {2.0, 6.5, 9.5}) {
            auto *badge = new CommonUi::ScoreBadge(container);
            badge->setScore(score, QString::number(score, 'f', 1));
            layout->addWidget(badge);
          }
          layout->addStretch(1);
          return container;
        }),
    row("tag-chip-editor/suggestions", "TagChipEditor", "TagChipEditor · suggestions",
        "Chips picked from a suggestion list.",
        [](QWidget *parent) {
          auto *editor = new CommonUi::TagChipEditor(parent);
          editor->setSuggestions({QStringLiteral("CORE"), QStringLiteral("UI"),
                                  QStringLiteral("DESKTOP")});
          editor->setTags({QStringLiteral("CORE"), QStringLiteral("UI")});
          return editor;
        }),
    row("tag-chip-editor/custom", "TagChipEditor", "TagChipEditor · free form",
        "Custom tags typed by the user, no suggestion list.",
        [](QWidget *parent) {
          auto *editor = new CommonUi::TagChipEditor(parent);
          editor->setAllowCustomTags(true);
          editor->setTags({QStringLiteral("dynamic-tag")});
          return editor;
        }),
    row("tag-chip-editor/read-only", "TagChipEditor", "TagChipEditor · read only",
        "Chips displayed without add or remove affordances.",
        [](QWidget *parent) {
          auto *editor = new CommonUi::TagChipEditor(parent);
          editor->setEditable(false);
          editor->setTags({QStringLiteral("LOCKED"), QStringLiteral("STATIC")});
          return editor;
        }),
  }});

  groups.append({QStringLiteral("Panels and popovers"), {
    row("panel/content", "Panel", "Panel · recessed content surface",
        "General content surface for list panes, editors, and other single-column layouts.",
        [](QWidget *parent) {
          auto *panel = new CommonUi::Panel(parent);
          panel->contentLayout()->addWidget(new QLabel(QStringLiteral("Panel content"), panel));
          return panel;
        }),
    row("footer-panel/groups", "FooterPanel", "FooterPanel · left and right groups",
        "Compact footer with controls separated into left and right groups.",
        [](QWidget *parent) {
          auto *panel = new CommonUi::FooterPanel(parent);
          panel->leftLayout()->addWidget(new QLabel(QStringLiteral("3 peers"), panel), 0,
                                         Qt::AlignVCenter);
          panel->addLeftDivider();
          panel->leftLayout()->addWidget(new QLabel(QStringLiteral("Connected"), panel), 0,
                                         Qt::AlignVCenter);
          panel->rightLayout()->addWidget(new QLabel(QStringLiteral("Updated just now"), panel), 0,
                                          Qt::AlignVCenter);
          return panel;
        }),
    row("inset-panel/status-divider", "InsetPanel", "InsetPanel · status and action",
        "Compact related controls separated by a themed divider.",
        [](QWidget *parent) {
          auto *panel = new CommonUi::InsetPanel(parent);
          panel->contentLayout()->addWidget(new QLabel(QStringLiteral("3 peers"), panel), 0,
                                            Qt::AlignVCenter);
          panel->addDivider();
          panel->contentLayout()->addWidget(new QLabel(QStringLiteral("Connect"), panel), 0,
                                            Qt::AlignVCenter);
          return panel;
        }),
    row("popover-card/body", "PopoverCard", "PopoverCard",
        "The shared floating card used for popovers.",
        [](QWidget *parent) {
          auto *card = new CommonUi::PopoverCard(parent);
          card->setFixedHeight(80);
          return card;
        }),
    row("hover-popover/content", "HoverPopover", "HoverPopover",
        "Card that appears next to the widget it describes.",
        [](QWidget *parent) {
          auto *popover = new CommonUi::HoverPopover(parent);
          popover->setContentWidget(new QLabel(QStringLiteral("Hover details"), popover));
          return popover;
        }),
    row("text-popover/text", "TextPopover", "TextPopover",
        "Hover card specialised for a paragraph of text.",
        [](QWidget *parent) {
          auto *popover = new CommonUi::TextPopover(parent);
          popover->setFixedHeight(70);
          return popover;
        }),
    row("search-help-popover/html", "SearchHelpPopover", "SearchHelpPopover",
        "Rich-text help card opened by the search bar's question button.",
        [](QWidget *parent) {
          auto *popover = new CommonUi::SearchHelpPopover(parent);
          popover->setHtml(QStringLiteral("<b>Filters</b><br>content: tag: year:"));
          return popover;
        }),
    row("effect-slider-popover/range", "EffectSliderPopover", "EffectSliderPopover",
        "Signed slider popover used for tempo and pitch.",
        [](QWidget *parent) {
          auto *popover = new CommonUi::EffectSliderPopover(-20, 20, true, parent);
          popover->setValue(6);
          return popover;
        }),
    row("empty-state/action", "EmptyState", "EmptyState · title, message, action",
        "The shared empty view with a primary action.",
        [](QWidget *parent) {
          auto *state = new CommonUi::EmptyState(parent);
          state->setTitle(QStringLiteral("Nothing here yet"));
          state->setMessage(QStringLiteral("Add a folder to start indexing."));
          state->setAction(QStringLiteral("Add folder"));
          return state;
        }),
    row("undo-toast/title", "UndoToast", "UndoToast",
        "Slim toast with an Undo action, as posted after a destructive edit.",
        [](QWidget *parent) {
          return new CommonUi::UndoToast(QStringLiteral("3 files removed"), parent);
        }),
    row("error-toast/api-error", "ErrorToast", "ErrorToast",
        "Failed-request toast; clicking it opens the details dialog.",
        [](QWidget *parent) { return new CommonUi::ErrorToast(sampleError(), parent); }),
    row("persistent-menu/checkable", "PersistentMenu", "PersistentMenu · stays open",
        "Menu whose checkable entries keep it open while toggling.",
        [](QWidget *parent) {
          auto *container = new QWidget(parent);
          auto *layout = new QHBoxLayout(container);
          auto *button = new CommonUi::SmallButton(QStringLiteral("View"), container);
          auto *menu = new CommonUi::PersistentMenu(button);
          menu->addCheckableAction(QStringLiteral("Show hidden"), true);
          menu->addCheckableAction(QStringLiteral("Group by folder"));
          button->setMenu(menu);
          layout->addWidget(button);
          layout->addStretch(1);
          return container;
        }),
    row("selection-popup/multi", "SelectionPopupBox", "SelectionPopupBox · multi select",
        "Searchable multi-select popup with an \"All\" clear option.",
        [](QWidget *parent) {
          auto *popup = new CommonUi::SelectionPopupBox(
              {QStringLiteral("Alpha"), QStringLiteral("Beta"), QStringLiteral("Gamma")},
              {QStringLiteral("Beta")}, parent, false, QStringLiteral("Pick:"),
              QStringLiteral("Filter…"), true);
          popup->setFixedHeight(160);
          return popup;
        }),
    row("tag-popup/tags", "TagPopupBox", "TagPopupBox",
        "Tag selection popup: selected tags first, then the rest.",
        [](QWidget *parent) {
          auto *popup = new CommonUi::TagPopupBox(
              {QStringLiteral("CORE"), QStringLiteral("UI"), QStringLiteral("DESKTOP")},
              {QStringLiteral("UI")}, parent);
          popup->setFixedHeight(160);
          return popup;
        }),
  }});

  groups.append({QStringLiteral("Lists, tables and tabs"), {
    row("table-widget/hover", "TableWidget", "TableWidget · hover band",
        "Row hover highlight over a table with a stretch column.",
        [](QWidget *parent) {
          auto *table = new CommonUi::TableWidget(4, 3, parent);
          table->setHorizontalHeaderLabels({QStringLiteral("Name"), QStringLiteral("Kind"),
                                            QStringLiteral("Size")});
          for (int row = 0; row < 4; ++row) {
            table->setItem(row, 0, new QTableWidgetItem(QStringLiteral("Row %1").arg(row + 1)));
            table->setItem(row, 1, new QTableWidgetItem(QStringLiteral("video")));
            table->setItem(row, 2, new QTableWidgetItem(QStringLiteral("1.2 GiB")));
          }
          table->setResizableColumns(0);
          table->setHoverRowHighlight(true);
          table->setFixedHeight(180);
          return table;
        }),
    row("table-widget/divider", "TableWidget", "TableWidget · section divider",
        "Divider shade after a row groups the table by section.",
        [](QWidget *parent) {
          auto *table = new CommonUi::TableWidget(6, 2, parent);
          for (int row = 0; row < 6; ++row) {
            table->setItem(row, 0, new QTableWidgetItem(QStringLiteral("Item %1").arg(row + 1)));
          }
          table->setRowDividerAfterRow(2);
          table->setFixedHeight(200);
          return table;
        }),
    row("lazy-file-tree/root", "LazyFileTreeWidget", "LazyFileTreeWidget · root",
        "Lazily populated tree over a directory.",
        [](QWidget *parent) {
          auto *tree = new CommonUi::LazyFileTreeWidget(parent);
          tree->setRootPath(sampleDirectory().path());
          tree->setSingleClickExpands(true);
          tree->setFixedHeight(180);
          return tree;
        }),
    row("lazy-file-tree/checkable", "LazyFileTreeWidget", "LazyFileTreeWidget · checkboxes",
        "Checkable rows with deletion enabled, as in a library scan.",
        [](QWidget *parent) {
          auto *tree = new CommonUi::LazyFileTreeWidget(parent);
          tree->setRootPath(sampleDirectory().path());
          tree->setCheckboxesEnabled(true);
          tree->setFileDeletionEnabled(true);
          tree->setFixedHeight(180);
          return tree;
        }),
    row("splitter/grip", "GripSplitter", "GripSplitter · grip handle",
        "Two panes with the shared grip handle between them.",
        [](QWidget *parent) {
          auto *splitter = new CommonUi::GripSplitter(Qt::Horizontal, parent);
          splitter->addWidget(new QLabel(QStringLiteral("Left pane"), splitter));
          splitter->addWidget(new QLabel(QStringLiteral("Right pane"), splitter));
          splitter->setSizes({120, 120});
          splitter->setFixedHeight(80);
          return splitter;
        }),
    row("splitter/persisted", "PersistedSplitter", "PersistedSplitter · saved sizes",
        "Grip splitter that restores its sizes from the app's state file.",
        [](QWidget *parent) {
          auto *splitter = new CommonUi::PersistedSplitter(Qt::Horizontal, parent);
          splitter->addWidget(new QLabel(QStringLiteral("Master"), splitter));
          splitter->addWidget(new QLabel(QStringLiteral("Detail"), splitter));
          splitter->setDefaultSizes({100, 140});
          splitter->enablePersistence(QStringLiteral("style-debugger"), QStringLiteral("catalog"));
          splitter->setFixedHeight(80);
          return splitter;
        }),
    row("path-list-editor/rows", "PathListEditor", "PathListEditor · rows",
        "Editable list of folders with add and remove affordances.",
        [](QWidget *parent) {
          auto *editor = new CommonUi::PathListEditor(QStringLiteral("Watch folders"),
                                                      QStringLiteral("Scanned on every start."),
                                                      parent);
          editor->setPaths({QStringLiteral("/usr/share"), QStringLiteral("/tmp")});
          editor->setViewHeight(96);
          return editor;
        }),
    row("master-detail/model", "MasterDetailView", "MasterDetailView",
        "Searchable master list beside a detail pane, sizes pinned.",
        [](QWidget *parent) {
          auto *view = new CommonUi::MasterDetailView(parent);
          view->setModel(sampleModel(12, view));
          view->setInitialSplitterSizes({200, 240});
          view->setDetailWidget(new QLabel(QStringLiteral("Detail pane"), view));
          view->setFixedHeight(240);
          return view;
        }),
    row("tab-widget/close-and-add", "TabWidget", "TabWidget · close and add",
        "Tabs with inset close buttons and the trailing \"+\".",
        [](QWidget *parent) {
          auto *tabs = new CommonUi::TabWidget(parent);
          for (int index = 1; index <= 3; ++index) {
            tabs->addTab(new QLabel(QStringLiteral("Page %1").arg(index)),
                         QStringLiteral("Tab %1").arg(index));
          }
          tabs->setCloseButtonsVisible(true);
          tabs->setAddTabButtonVisible(true);
          tabs->setFixedHeight(120);
          return tabs;
        }),
    row("tab-widget/document", "TabWidget", "TabWidget · document mode",
        "Borderless panes, for a document window rather than a settings page.",
        [](QWidget *parent) {
          auto *tabs = new CommonUi::TabWidget(parent);
          tabs->addTab(new QLabel(QStringLiteral("Document")), QStringLiteral("open.txt"));
          tabs->setDocumentMode(true);
          tabs->setFixedHeight(100);
          return tabs;
        }),
    row("tab-bar/close-buttons", "TabBar", "TabBar · close buttons",
        "The bare tab bar the tab widget installs.",
        [](QWidget *parent) {
          auto *bar = new CommonUi::TabBar(parent);
          bar->addTab(QStringLiteral("One"));
          bar->addTab(QStringLiteral("Two"));
          bar->setCloseButtonsVisible(true);
          return bar;
        }),
  }});

  groups.append({QStringLiteral("Cards, media and values"), {
    row("equalizer-button/pending", "EqualizerButton", "EqualizerButton · active",
        "Header button that marks non-flat equalizer settings.",
        [](QWidget *parent) {
          auto *button = new CommonUi::EqualizerButton(parent);
          button->setChangesPending(true);
          return button;
        }),
    row("media-card/poster", "MediaCard", "MediaCard · poster and title",
        "Poster card with a wrapped caption.",
        [](QWidget *parent) {
          auto *card = new CommonUi::MediaCard(parent);
          useSamplePoster(card);
          auto *title = new QLabel(QStringLiteral("Movie title"));
          title->setAlignment(Qt::AlignCenter);
          title->setWordWrap(true);
          card->contentLayout()->addWidget(title);
          return card;
        }),
    row("media-header-panel/beside", "MediaHeaderPanel", "MediaHeaderPanel · poster beside synopsis",
        "Episode header with poster, synopsis and score.",
        [](QWidget *parent) {
          auto *panel = new CommonUi::MediaHeaderPanel(
              CommonUi::MediaHeaderPanel::Layout::PosterBesideSynopsis, parent);
          panel->setPoster(samplePoster());
          panel->setSynopsis(QStringLiteral("A long synopsis that wraps beside the poster."));
          panel->setScore(9);
          panel->setFixedHeight(220);
          return panel;
        }),
    row("media-header-panel/above", "MediaHeaderPanel", "MediaHeaderPanel · poster above",
        "The same header stacked for narrow panes and cards.",
        [](QWidget *parent) {
          auto *panel = new CommonUi::MediaHeaderPanel(
              CommonUi::MediaHeaderPanel::Layout::PosterAboveSynopsis, parent);
          panel->setPoster(samplePoster());
          panel->setPosterFixedWidth(96);
          panel->setSynopsis(QStringLiteral("Stacked layout for a narrow pane."));
          panel->setFixedHeight(240);
          return panel;
        }),
    row("equalizer-panel/default", "EqualizerPanel", "EqualizerPanel · full deck",
        "Ten bands, preamp and the live tempo/pitch popovers.",
        [](QWidget *parent) { return new CommonUi::EqualizerPanel(sampleEffects(), parent); }),
    row("equalizer-panel/minimal", "EqualizerPanel", "EqualizerPanel · flat-only",
        "Same deck with the live effect popovers and download action hidden.",
        [](QWidget *parent) {
          CommonUi::EqualizerPanel::Options options;
          options.showTempo = false;
          options.showPitch = false;
          options.showDownload = false;
          return new CommonUi::EqualizerPanel(sampleEffects(), options, parent);
        }),
    row("waveform-bar/position", "WaveformBar", "WaveformBar · position and loop",
        "Seek bar with a play head and A/B loop markers, no decoded file.",
        [](QWidget *parent) {
          auto *bar = new CommonUi::WaveformBar(parent);
          bar->setDuration(1000 * 60 * 4);
          bar->setPosition(1000 * 60 * 2);
          bar->setLoopPoints(1000 * 30, 1000 * 90);
          bar->setFixedHeight(90);
          return bar;
        }),
    row("meter-bar/determinate", "MeterBar", "MeterBar · determinate",
        "Bounded bar with a caption.",
        [](QWidget *parent) {
          auto *bar = new CommonUi::MeterBar(parent);
          bar->setCaption(QStringLiteral("Disk usage"));
          bar->setRange(0, 100);
          bar->setValue(68);
          return bar;
        }),
    row("meter-bar/indeterminate", "MeterBar", "MeterBar · indeterminate",
        "Same bar when the total is unknown.",
        [](QWidget *parent) {
          auto *bar = new CommonUi::MeterBar(parent);
          bar->setCaption(QStringLiteral("Scanning…"));
          bar->setIndeterminate(true);
          return bar;
        }),
    row("heatmap-grid/data", "HeatmapGridWidget", "HeatmapGridWidget",
        "Activity grid with row and column headers.",
        [](QWidget *parent) {
          auto *grid = new CommonUi::HeatmapGridWidget(parent);
          const QStringList rows{QStringLiteral("Mon"), QStringLiteral("Tue")};
          const QStringList columns{QStringLiteral("AM"), QStringLiteral("PM")};
          // Cell has more optional fields than a gallery row needs, so the
          // four used here are set by name instead of a brace list.
          auto cell = [](int row, int col, double value) {
            CommonUi::HeatmapGridWidget::Cell entry;
            entry.row = row;
            entry.col = col;
            entry.value = value;
            entry.tooltip = QString::number(value);
            return entry;
          };
          grid->setData(rows, columns,
                        {cell(0, 0, 1.0), cell(0, 1, 4.0), cell(1, 0, 2.0), cell(1, 1, 8.0)});
          grid->setMarkedCoordinate(1, 1);
          grid->setFixedHeight(140);
          return grid;
        }),
    row("file-preview-pane/text", "FilePreviewPane", "FilePreviewPane · text file",
        "Preview of a text file with the header strip.",
        [](QWidget *parent) {
          auto *pane = new CommonUi::FilePreviewPane(parent);
          pane->setFixedHeight(200);
          pane->showFile(sampleTextFile());
          return pane;
        }),
  }});

  groups.append({QStringLiteral("Application chrome"), {
    row("ui-scale-selector/percent", "UiScaleSelector", "UiScaleSelector · percentage",
        "The shared UI scale stepper.",
        [](QWidget *parent) {
          auto *selector = new CommonUi::UiScaleSelector(parent);
          selector->setPercent(125);
          return selector;
        }),
    row("ui-settings-dialog/scale", "UiSettingsDialog", "UiSettingsDialog · scale tab",
        "Settings dialog for the UI scale, built on SettingsDialogBase.",
        [](QWidget *parent) {
          return new CommonUi::UiSettingsDialog(QStringLiteral("style-debugger"),
                                                QStringLiteral("Interface"), parent);
        }),
  }});

  groups.append({QStringLiteral("Editors"), {
    row("code-text-edit/line-numbers", "CodeTextEdit", "CodeTextEdit · line numbers",
        "Plain-text code editor with the shared line-number gutter.",
        [](QWidget *parent) {
          auto *editor = new CommonUi::CodeTextEdit(parent);
          editor->setPlainText(QStringLiteral("int main() {\n  return 0;\n}"));
          editor->setLineNumbersVisible(true);
          editor->setFixedHeight(120);
          return editor;
        }),
  }});

  groups.append({QStringLiteral("Dialogs"), {
    row("error-details-dialog/api-error", "ErrorDetailsDialog", "ErrorDetailsDialog",
        "Details dialog for a failed request.",
        [](QWidget *parent) { return new CommonUi::ErrorDetailsDialog(sampleError(), parent); }),
    row("preview-dialog/image", "PreviewDialog", "PreviewDialog",
        "Image preview shell.",
        [](QWidget *parent) { return new CommonUi::PreviewDialog(samplePhoto(), parent); }),
    row("shortcut-help-dialog/entries", "ShortcutHelpDialog", "ShortcutHelpDialog",
        "Keyboard shortcut reference.",
        [](QWidget *parent) {
          return new CommonUi::ShortcutHelpDialog(
              {{QKeySequence(QStringLiteral("Ctrl+F")), QStringLiteral("Focus search")},
               {QKeySequence(QStringLiteral("Ctrl+S")), QStringLiteral("Save")}},
              parent, QStringLiteral("Shortcuts"));
        }),
    row("settings-dialog-base/fields", "SettingsDialogBase", "SettingsDialogBase",
        "Settings shell with one tab of shared fields.",
        [](QWidget *parent) {
          auto *dialog = new CommonUi::SettingsDialogBase(QStringLiteral("Settings"), parent);
          QVBoxLayout *tab = dialog->addTab(QStringLiteral("General"));
          dialog->addSectionHeader(tab, QStringLiteral("Library"));
          dialog->addLineEdit(tab, QStringLiteral("Label"), QStringLiteral("Library"),
                              QString(), QStringLiteral("Shown in the window title."));
          dialog->addCheckBox(tab, QStringLiteral("Scan on startup"), true);
          return dialog;
        }),
    row("issues-dialog/log", "IssuesDialog", "IssuesDialog",
        "Batched issue log dialog.",
        [](QWidget *parent) {
          auto *log = new CommonUi::IssueLog(parent);
          log->add(QStringLiteral("thumbnail-missing"), CommonUi::IssueSeverity::Warning,
                   QStringLiteral("Thumbnail missing"), QStringLiteral("episode-01.mkv"));
          return new CommonUi::IssuesDialog(log, parent);
        }),
  }});

  groups.append({QStringLiteral("Delegates"), {
    row("delegate/standard-list-item", "StandardListItemDelegate",
        "StandardListItemDelegate · list row",
        "The shared list row painter, with search highlighting.",
        [](QWidget *parent) {
          auto *view = new QListWidget(parent);
          view->addItems({QStringLiteral("Alpha"), QStringLiteral("Beta")});
          view->setItemDelegate(new CommonUi::StandardListItemDelegate(view));
          view->setFixedHeight(90);
          return view;
        }),
    row("delegate/row-selection", "RowSelectionDelegate", "RowSelectionDelegate · table rows",
        "Selection chrome for table and tree rows.",
        [](QWidget *parent) {
          auto *table = new QTableWidget(3, 2, parent);
          table->setItemDelegate(new CommonUi::RowSelectionDelegate(table));
          for (int row = 0; row < 3; ++row) {
            table->setItem(row, 0, new QTableWidgetItem(QStringLiteral("Cell %1").arg(row)));
          }
          table->setFixedHeight(120);
          return table;
        }),
    row("delegate/combo-box", "ComboBoxDelegate", "ComboBoxDelegate · inline column",
        "A column edited through a combo box of fixed options.",
        [](QWidget *parent) {
          auto *table = new QTableWidget(3, 2, parent);
          table->setItemDelegateForColumn(
              1, new CommonUi::ComboBoxDelegate(
                     {QStringLiteral("Pending"), QStringLiteral("Done")}, table));
          table->setItem(0, 0, new QTableWidgetItem(QStringLiteral("Task")));
          table->setItem(0, 1, new QTableWidgetItem(QStringLiteral("Pending")));
          table->setFixedHeight(120);
          return table;
        }),
  }});

  return groups;
}

QVector<QPair<QString, QString>> catalogAllowlist() {
  return {
      {QStringLiteral("BaseCardDelegate"),
       QStringLiteral("abstract row painter; shown through CardDelegate rows")},
      {QStringLiteral("InteractiveCardDelegate"),
       QStringLiteral("abstract card delegate: apps supply the card action areas")},
      {QStringLiteral("CodeViewDialog"),
       QStringLiteral("modal dialog opened through its static showText helper")},
      {QStringLiteral("HistoryCompleter"),
       QStringLiteral("completion helper attached to a field; shown by search-bar/history")},
      {QStringLiteral("PathCompleter"),
       QStringLiteral("completion helper attached to a field; no standalone appearance")},
      {QStringLiteral("TemplateCompleter"),
       QStringLiteral("completion helper attached to a field; no standalone appearance")},
      {QStringLiteral("OverlayPanel"),
       QStringLiteral("covers its host window, so it cannot be a grid cell")},
      {QStringLiteral("InAppToast"),
       QStringLiteral("paints over its host window, so it cannot be a grid cell")},
      {QStringLiteral("ResizeGripHandle"),
       QStringLiteral("internal grip of ResizableTextEdit; shown by that row")},
      {QStringLiteral("SearchableItemPickerDialog"),
       QStringLiteral("modal template picker; needs an item list from the app")},
      {QStringLiteral("UndoController"),
       QStringLiteral("non-visual stack manager that drives dialogs")},
  };
}

} // namespace StyleDebugger
