import { describe, expect, it } from "vitest";
import { fireEvent, render, screen } from "@testing-library/svelte";
import Button from "../src/lib/components/Button.svelte";
import CheckBox from "../src/lib/components/CheckBox.svelte";
import TextInput from "../src/lib/components/TextInput.svelte";
import MeterBar from "../src/lib/components/MeterBar.svelte";
import ProgressBar from "../src/lib/components/ProgressBar.svelte";
import ScoreBadge from "../src/lib/components/ScoreBadge.svelte";
import RadioGroup from "../src/lib/components/RadioGroup.svelte";
import DataTable from "../src/lib/components/DataTable.svelte";
import StandardListView from "../src/lib/components/StandardListView.svelte";
import TagBadge from "../src/lib/components/TagBadge.svelte";
import Toggle from "../src/lib/components/Toggle.svelte";
import ButtonGroup from "../src/lib/components/ButtonGroup.svelte";
import ConfirmButton from "../src/lib/components/ConfirmButton.svelte";
import FeedbackButton from "../src/lib/components/FeedbackButton.svelte";
import CalendarWidget from "../src/lib/components/CalendarWidget.svelte";
import Dial from "../src/lib/components/Dial.svelte";
import LcdNumber from "../src/lib/components/LcdNumber.svelte";
import TabBar from "../src/lib/components/TabBar.svelte";
import Tree from "../src/lib/components/Tree.svelte";
import SearchBar from "../src/lib/components/SearchBar.svelte";
import { getTagStyle } from "../src/lib/utilities/color";
import { tokens } from "../src/lib/tokens/tokens";

describe("Button", () => {
  it("renders the requested variant and label", () => {
    render(Button, { props: { variant: "primary", children: undefined } });
    const button = screen.getByRole("button");
    expect(button).toHaveAttribute("data-variant", "primary");
    expect(button).toHaveAttribute("type", "button");
  });

  // QPushButton with checkable set toggles its own state; aria-pressed is the
  // contract a screen reader and the test both read.
  it("toggles a checkable button and reports the state", async () => {
    render(Button, { props: { checkable: true, checked: false } });
    const button = screen.getByRole("button");
    expect(button).toHaveAttribute("aria-pressed", "false");
    await fireEvent.click(button);
    expect(button).toHaveAttribute("aria-pressed", "true");
  });

  it("does not activate when disabled", async () => {
    let clicks = 0;
    render(Button, { props: { disabled: true, onclick: () => clicks++ } });
    await fireEvent.click(screen.getByRole("button"));
    expect(clicks).toBe(0);
  });
});

describe("CheckBox", () => {
  it("draws three dots in the partial state instead of a tick", () => {
    const { container } = render(CheckBox, {
      props: { checked: true, indeterminate: true, label: "Tristate" },
    });
    expect(container.querySelector(".cui-checkbox__dots")).not.toBeNull();
    expect(container.querySelector(".cui-checkbox__tick")).toBeNull();
    expect(screen.getByText("Tristate")).toBeInTheDocument();
  });

  it("reports the checked state on its accessible element", () => {
    render(CheckBox, { props: { checked: true, label: "Checked" } });
    expect(screen.getByRole("checkbox")).toHaveAttribute("aria-checked", "true");
  });
});

describe("TextInput", () => {
  it("empties the field from its clear affordance", async () => {
    let cleared = 0;
    render(TextInput, {
      props: { value: "Editable text", clearable: true, onclear: () => cleared++ },
    });
    const field = screen.getByRole("textbox") as HTMLInputElement;
    expect(field.value).toBe("Editable text");
    await fireEvent.click(screen.getByRole("button", { name: "Clear" }));
    expect(field.value).toBe("");
    expect(cleared).toBe(1);
  });

  it("marks an invalid field", () => {
    render(TextInput, { props: { value: "bad", validation: "error" } });
    expect(screen.getByRole("textbox")).toHaveAttribute("aria-invalid", "true");
  });
});

describe("MeterBar", () => {
  it("fills the track to the clamped value", () => {
    const { container } = render(MeterBar, { props: { value: 0.45 } });
    const chunk = container.querySelector(".cui-meter__chunk") as HTMLElement;
    expect(chunk.style.width).toBe("45%");
    expect(screen.getByRole("progressbar")).toHaveAttribute("aria-valuenow", "45");
  });

  it("clamps out-of-range values", () => {
    const { container } = render(MeterBar, { props: { value: 1.4 } });
    expect((container.querySelector(".cui-meter__chunk") as HTMLElement).style.width).toBe("100%");
  });
});

describe("ProgressBar", () => {
  it("fills the groove to the clamped value and reports it", () => {
    const { container } = render(ProgressBar, { props: { value: 0.65 } });
    const fill = container.querySelector(".cui-progress__fill") as HTMLElement;
    expect(fill.style.width).toBe("65%");
    expect(screen.getByRole("progressbar")).toHaveAttribute("aria-valuenow", "65");
    expect(screen.getByText("65%")).toBeInTheDocument();
  });

  it("clamps out-of-range values", () => {
    const { container } = render(ProgressBar, { props: { value: 1.4 } });
    expect((container.querySelector(".cui-progress__fill") as HTMLElement).style.width).toBe(
      "100%",
    );
  });

  it("fills a vertical groove from the bottom without a value label", () => {
    const { container } = render(ProgressBar, { props: { value: 0.8, vertical: true } });
    expect((container.querySelector(".cui-progress__fill") as HTMLElement).style.height).toBe(
      "80%",
    );
    expect(container.querySelector(".cui-progress__value")).toBeNull();
  });

  it("omits the value on an indeterminate bar", () => {
    const { container } = render(ProgressBar, { props: { indeterminate: true } });
    expect(container.querySelector(".cui-progress__fill--indeterminate")).not.toBeNull();
    expect(screen.getByRole("progressbar")).not.toHaveAttribute("aria-valuenow");
  });
});

describe("ScoreBadge", () => {
  // scoreColor() bands: high/excellent/exceptional thresholds come from the
  // badge tokens, and the excellent band has its own ink.
  it("uses the excellent band's fill and ink above 9.0", () => {
    const { container } = render(ScoreBadge, { props: { score: 9.5 } });
    const badge = container.querySelector(".cui-score") as HTMLElement;
    expect(badge.style.getPropertyValue("--cui-score-fill")).toBe(
      tokens["semantic.color.score.excellent"],
    );
    expect(badge.style.getPropertyValue("--cui-score-ink")).toBe(
      tokens["semantic.color.score.excellent-ink"],
    );
  });

  it("falls back to the danger band below the mid threshold", () => {
    const { container } = render(ScoreBadge, { props: { score: 3 } });
    const badge = container.querySelector(".cui-score") as HTMLElement;
    expect(badge.style.getPropertyValue("--cui-score-fill")).toBe(
      tokens["semantic.color.accent.danger"],
    );
  });

  it("renders the score at one decimal", () => {
    render(ScoreBadge, { props: { score: 7.25 } });
    expect(screen.getByText("7.3")).toBeInTheDocument();
  });
});

describe("RadioGroup", () => {
  it("selects one option and moves the indicator", async () => {
    const { container } = render(RadioGroup, {
      props: {
        value: "a",
        label: "Options",
        options: [
          { value: "a", label: "Option A" },
          { value: "b", label: "Option B" },
        ],
      },
    });
    const radios = screen.getAllByRole("radio");
    expect(radios).toHaveLength(2);
    await fireEvent.click(radios[1]!);
    expect(radios[1]).toHaveAttribute("aria-checked", "true");
    expect(container.querySelectorAll(".cui-radio__disc[data-checked='true']")).toHaveLength(1);
  });
});

describe("DataTable", () => {
  const rows = Array.from({ length: 40 }, (_, index) => ({
    id: `row-${index}`,
    title: `Row ${String(index).padStart(2, "0")}`,
    rating: 40 - index,
  }));
  const columns = [
    { key: "title", header: "Title", width: 200 },
    { key: "rating", header: "Rating", width: 80, align: "end" as const },
  ];

  it("renders a header per column and reports the sort state", async () => {
    render(DataTable, { props: { rows, columns, height: "400px" } });
    const headers = screen.getAllByRole("columnheader");
    expect(headers).toHaveLength(2);
    expect(headers[0]).toHaveAttribute("aria-sort", "none");

    await fireEvent.click(screen.getByRole("button", { name: /Title/ }));
    expect(screen.getAllByRole("columnheader")[0]).toHaveAttribute("aria-sort", "ascending");
  });

  // The virtualizer is the reason the gallery can hold 10,000 rows: only the
  // viewport plus the overscan exists in the DOM, while the spacer keeps the
  // scroll extent of the whole model. jsdom has no layout, so the viewport is
  // zero-height here; what is asserted is the arithmetic and the bound.
  it("renders a bounded window and reserves the full scroll extent", () => {
    const { container } = render(DataTable, { props: { rows, columns, height: "400px" } });
    expect(container.querySelectorAll(".cui-table__row").length).toBeLessThan(rows.length);
    const spacer = container.querySelector(".cui-table__spacer") as HTMLElement;
    expect(spacer.style.height).toBe(
      `${rows.length * tokens["component.list.row-height-compact"]}px`,
    );
  });

  it("updates the spacer height reactively when rows change", async () => {
    const { container, rerender } = render(DataTable, {
      props: { rows, columns, height: "400px" },
    });
    const spacer = container.querySelector(".cui-table__spacer") as HTMLElement;
    expect(spacer.style.height).toBe(
      `${40 * tokens["component.list.row-height-compact"]}px`,
    );
    await rerender({ rows: rows.slice(0, 5), columns, height: "400px" });
    expect(spacer.style.height).toBe(
      `${5 * tokens["component.list.row-height-compact"]}px`,
    );
  });
});

describe("StandardListView", () => {
  const items = Array.from({ length: 10 }, (_, index) => ({
    id: `item-${index}`,
    title: `Item ${index}`,
    subtitle: `Sub ${index}`,
  }));

  it("updates total spacer height when filtered items change", async () => {
    const { container, rerender } = render(StandardListView, { props: { items } });
    const spacer = container.querySelector(".cui-listview__spacer") as HTMLElement;
    expect(spacer.style.height).toBe("480px");
    await rerender({ items: items.slice(0, 2) });
    expect(spacer.style.height).toBe("96px");
  });

  it("navigates selection with ArrowDown and activates on Enter", async () => {
    let activated = "";
    render(StandardListView, {
      props: {
        items,
        activeId: "item-0",
        onActivate: (item) => (activated = item.id),
      },
    });
    const listbox = screen.getByRole("listbox");
    await fireEvent.keyDown(listbox, { key: "ArrowDown" });
    await fireEvent.keyDown(listbox, { key: "Enter" });
    expect(activated).toBe("item-1");
  });
});

describe("TagBadge", () => {
  it("renders the deterministic tag style and triggers removal", async () => {
    let removed = "";
    const { container } = render(TagBadge, {
      props: {
        tag: "AMBIENT",
        removable: true,
        onRemove: (tag) => (removed = tag),
      },
    });
    const badge = container.querySelector(".cui-tag-badge") as HTMLElement;
    const expected = getTagStyle("AMBIENT");
    expect(badge.style.color).not.toBe("");
    expect(expected.bg).toMatch(/^#/);
    await fireEvent.click(screen.getByRole("button", { name: "Remove tag AMBIENT" }));
    expect(removed).toBe("AMBIENT");
  });
});

describe("Toggle and ButtonGroup", () => {
  it("toggles pressed state on click", async () => {
    render(Toggle, { props: { pressed: false, label: "Auto-save" } });
    const toggle = screen.getByRole("button", { name: "Auto-save" });
    expect(toggle).toHaveAttribute("aria-pressed", "false");
    await fireEvent.click(toggle);
    expect(toggle).toHaveAttribute("aria-pressed", "true");
  });

  it("selects segment buttons inside ButtonGroup", async () => {
    let selected = -1;
    render(ButtonGroup, {
      props: {
        items: [
          { id: 0, label: "Day" },
          { id: 1, label: "Week" },
        ],
        selectedId: 0,
        onSelect: (id) => (selected = id),
      },
    });
    await fireEvent.click(screen.getByRole("button", { name: "Week" }));
    expect(selected).toBe(1);
  });
});

describe("ConfirmButton and FeedbackButton", () => {
  it("requires a second click to confirm", async () => {
    let confirmed = 0;
    render(ConfirmButton, {
      props: {
        text: "Delete",
        confirmText: "Confirm delete",
        confirmTimeoutMs: 0,
        onConfirmed: () => confirmed++,
      },
    });
    const button = screen.getByRole("button", { name: "Delete" });
    await fireEvent.click(button);
    expect(confirmed).toBe(0);
    expect(screen.getByRole("button", { name: "Confirm delete" })).toBeInTheDocument();
    await fireEvent.click(button);
    expect(confirmed).toBe(1);
  });

  it("shows transient feedback text after click", async () => {
    render(FeedbackButton, {
      props: { text: "Copy", feedbackText: "Copied!", resetTimeoutMs: 0 },
    });
    const button = screen.getByRole("button", { name: "Copy" });
    await fireEvent.click(button);
    expect(screen.getByRole("button", { name: "Copied!" })).toBeInTheDocument();
  });
});

describe("CalendarWidget, Dial, LcdNumber, TabBar, Tree, and SearchBar", () => {
  it("selects a day in CalendarWidget", async () => {
    let picked: { year: number; month: number; day: number } | null = null;
    render(CalendarWidget, {
      props: {
        year: 2025,
        month: 11,
        day: 19,
        onSelect: (d) => (picked = d),
      },
    });
    await fireEvent.click(screen.getByRole("button", { name: "22" }));
    expect(picked).toEqual({ year: 2025, month: 11, day: 22 });
  });

  it("updates Dial on ArrowUp and displays LcdNumber", async () => {
    let dialVal = 65;
    render(Dial, {
      props: { value: dialVal, onchange: (v) => (dialVal = v) },
    });
    const slider = screen.getByRole("slider", { name: "Dial" });
    await fireEvent.keyDown(slider, { key: "ArrowUp" });
    expect(dialVal).toBe(66);

    render(LcdNumber, { props: { value: dialVal } });
    // The flat LCD paints segments, not text: the digits are exposed through
    // the image's accessible name and one SVG per character.
    expect(screen.getByRole("img", { name: "66" })).toBeInTheDocument();
    expect(document.querySelectorAll(".cui-lcd__digit")).toHaveLength(2);
  });

  it("renders TabBar close/add actions and Tree columns", async () => {
    let closed = "";
    let added = 0;
    render(TabBar, {
      props: {
        tabs: [
          { value: "one", label: "One" },
          { value: "two", label: "Two" },
        ],
        closeButtonsVisible: true,
        addTabButtonVisible: true,
        onTabClose: (v) => (closed = v),
        onAddTab: () => added++,
      },
    });
    await fireEvent.click(screen.getByRole("button", { name: "Close Two" }));
    expect(closed).toBe("two");
    await fireEvent.click(screen.getByRole("button", { name: "Open another tab" }));
    expect(added).toBe(1);

    render(Tree, {
      props: {
        nodes: [{ id: "root", name: "Library", type: "10 items" }],
        label: "Sample tree",
      },
    });
    expect(screen.getByText("10 items")).toBeInTheDocument();
  });

  it("highlights grammar prefixes and toggles help in SearchBar", async () => {
    const { container } = render(SearchBar, {
      props: {
        value: "tag:4k",
        grammarPrefixes: ["tag:"],
        helpHtml: "<b>Syntax</b>",
      },
    });
    expect(container.querySelector(".cui-search-pill")?.textContent).toBe("tag:");
    await fireEvent.click(screen.getByRole("button", { name: "Search syntax help" }));
    expect(screen.getByText("Syntax")).toBeInTheDocument();
  });
});
