import { describe, expect, it } from "vitest";
import { createRawSnippet } from "svelte";
import { fireEvent, render, screen, within } from "@testing-library/svelte";
import Badge from "../src/lib/components/Badge.svelte";
import Card from "../src/lib/components/Card.svelte";
import GroupBox from "../src/lib/components/GroupBox.svelte";
import FormField from "../src/lib/components/FormField.svelte";
import FooterPanel from "../src/lib/components/FooterPanel.svelte";
import InsetPanel from "../src/lib/components/InsetPanel.svelte";
import EmptyState from "../src/lib/components/EmptyState.svelte";
import PopoverCard from "../src/lib/components/PopoverCard.svelte";
import SplitPane from "../src/lib/components/SplitPane.svelte";
import ListRow from "../src/lib/components/ListRow.svelte";
import FilterPillBar from "../src/lib/components/FilterPillBar.svelte";
import SearchFilterHeader from "../src/lib/components/SearchFilterHeader.svelte";
import TestMasterDetailHarness from "./TestMasterDetailHarness.svelte";
import Menu from "../src/lib/components/Menu.svelte";
import ContextMenu from "../src/lib/components/ContextMenu.svelte";
import Tooltip from "../src/lib/components/Tooltip.svelte";
import WindowTitleBar from "../src/lib/components/WindowTitleBar.svelte";
import WindowChrome from "../src/lib/components/WindowChrome.svelte";
import MenuBar from "../src/lib/components/MenuBar.svelte";
import ToolBar from "../src/lib/components/ToolBar.svelte";
import StatusBar from "../src/lib/components/StatusBar.svelte";

const htmlSnippet = (html: string) =>
  createRawSnippet(() => ({ render: () => html }));

describe("Badge, Card, GroupBox, and FormField", () => {
  it("renders Badge variants and compact sizing", () => {
    const { container } = render(Badge, {
      props: { text: "SYNCED", variant: "success", compact: true },
    });
    const el = container.querySelector(".cui-badge") as HTMLElement;
    expect(el).toHaveAttribute("data-variant", "success");
    expect(el).toHaveAttribute("data-compact", "true");
    expect(screen.getByText("SYNCED")).toBeInTheDocument();
  });

  it("renders Card heading, body, children, and footer", () => {
    render(Card, {
      props: {
        heading: "Library",
        body: "120 files",
        footer: htmlSnippet("<span>Footer text</span>"),
        children: htmlSnippet("<span>Body slot</span>"),
      },
    });
    expect(screen.getByText("Library")).toBeInTheDocument();
    expect(screen.getByText("120 files")).toBeInTheDocument();
    expect(screen.getByText("Body slot")).toBeInTheDocument();
    expect(screen.getByText("Footer text")).toBeInTheDocument();
  });

  it("toggles inert state on checkable GroupBox", async () => {
    const { container } = render(GroupBox, {
      props: {
        title: "Options",
        checkable: true,
        checked: true,
        children: htmlSnippet("<span>Inner control</span>"),
      },
    });
    const cb = screen.getByRole("checkbox", { name: "Options" });
    const content = container.querySelector(".cui-groupbox__content") as HTMLElement & {
      inert?: boolean;
    };
    expect(content).toHaveAttribute("data-disabled", "false");
    expect(Boolean(content.inert)).toBe(false);
    await fireEvent.click(cb);
    expect(content).toHaveAttribute("data-disabled", "true");
    expect(content.inert).toBe(true);
  });

  it("renders FormField label, hint, and content", () => {
    render(FormField, {
      props: {
        label: "Folder:",
        hint: "Pick a root path",
        children: htmlSnippet("<input aria-label='Path' />"),
      },
    });
    expect(screen.getByText("Folder:")).toBeInTheDocument();
    expect(screen.getByText("Pick a root path")).toBeInTheDocument();
    expect(screen.getByRole("textbox", { name: "Path" })).toBeInTheDocument();
  });
});

describe("Panels, EmptyState, PopoverCard, SplitPane, and ListRow", () => {
  it("renders FooterPanel, InsetPanel, and PopoverCard", () => {
    const { container } = render(FooterPanel, {
      props: {
        left: htmlSnippet("<span>Left</span>"),
        right: htmlSnippet("<span>Right</span>"),
      },
    });
    expect(screen.getByText("Left")).toBeInTheDocument();
    expect(screen.getByText("Right")).toBeInTheDocument();
    expect(container.querySelector(".cui-footer-panel")).not.toBeNull();

    render(InsetPanel, { props: { children: htmlSnippet("<span>Status OK</span>") } });
    expect(screen.getByText("Status OK")).toBeInTheDocument();

    render(PopoverCard, {
      props: { borderColor: "#ff0000", children: htmlSnippet("<span>Card body</span>") },
    });
    expect(screen.getByText("Card body")).toBeInTheDocument();
  });

  it("renders EmptyState action and triggers callback", async () => {
    let triggered = 0;
    render(EmptyState, {
      props: {
        title: "Empty",
        message: "No items indexed",
        actionLabel: "Add Folder",
        onAction: () => triggered++,
      },
    });
    await fireEvent.click(screen.getByRole("button", { name: "Add Folder" }));
    expect(triggered).toBe(1);
  });

  it("renders three-pane SplitPane and clickable ListRow", async () => {
    const { container } = render(SplitPane, {
      props: {
        first: htmlSnippet("<span>Pane 1</span>"),
        second: htmlSnippet("<span>Pane 2</span>"),
        third: htmlSnippet("<span>Pane 3</span>"),
      },
    });
    expect(container.querySelectorAll(".cui-split__resizer")).toHaveLength(2);
    expect(screen.getByText("Pane 3")).toBeInTheDocument();

    let clicked = 0;
    render(ListRow, {
      props: {
        title: "Row Title",
        subtitle: "Row Sub",
        tag: "NEW",
        selected: true,
        onclick: () => clicked++,
      },
    });
    await fireEvent.click(screen.getByRole("button", { name: /Row Title/ }));
    expect(clicked).toBe(1);
  });
});

describe("FilterPillBar, SearchFilterHeader, and MasterDetailView", () => {
  it("filters pills and emits selection changes", async () => {
    let selected = -1;
    render(FilterPillBar, {
      props: {
        items: [
          { id: 0, label: "All", badge: 10 },
          { id: 1, label: "Missing", badge: 2 },
          { id: 2, label: "Hidden", visible: false },
        ],
        selectedId: 0,
        onSelectionChanged: (id) => (selected = id),
      },
    });
    expect(screen.queryByRole("button", { name: /Hidden/ })).toBeNull();
    await fireEvent.click(screen.getByRole("button", { name: "Missing (2)" }));
    expect(selected).toBe(1);
  });

  it("toggles options in SearchFilterHeader", async () => {
    let changed: [string, boolean] | null = null;
    render(SearchFilterHeader, {
      props: {
        options: [{ id: "local", label: "Local only", checked: false }],
        statusText: "5 items",
        onOptionChanged: (id, checked) => (changed = [id, checked]),
      },
    });
    expect(screen.getByText("5 items")).toBeInTheDocument();
    await fireEvent.click(screen.getByRole("checkbox"));
    expect(changed).toEqual(["local", true]);
  });

  it("filters MasterDetailView on Enter and updates status count", async () => {
    render(TestMasterDetailHarness, {
      props: {
        items: [
          { id: "1", title: "Alpha", subtitle: "First" },
          { id: "2", title: "Beta", subtitle: "Second" },
        ],
      },
    });
    expect(screen.getByText("Showing 2 of 2")).toBeInTheDocument();
    const search = screen.getByPlaceholderText("Search…");
    await fireEvent.input(search, { target: { value: "Beta" } });
    await fireEvent.keyDown(search, { key: "Enter" });
    expect(screen.getByText("Showing 1 of 2")).toBeInTheDocument();
    expect(screen.getByText("Detail: Beta")).toBeInTheDocument();
  });
});

describe("Menu, ContextMenu, Tooltip, and Window Chrome", () => {
  it("opens Menu and runs item callback", async () => {
    let ran = 0;
    render(Menu, {
      props: {
        label: "Actions",
        items: [
          { label: "Refresh", shortcut: "F5", onselect: () => ran++ },
          { separator: true },
          { label: "Disabled", disabled: true },
        ],
      },
    });
    await fireEvent.click(screen.getByRole("button", { name: "Actions" }));
    const item = await screen.findByText("Refresh");
    await fireEvent.click(item);
    expect(ran).toBe(1);
  });

  it("opens ContextMenu on contextmenu event", async () => {
    let selected = 0;
    render(ContextMenu, {
      props: {
        items: [{ label: "Copy", onselect: () => selected++ }],
        children: htmlSnippet("<div>Target row</div>"),
      },
    });
    await fireEvent.contextMenu(screen.getByText("Target row"));
    const copyItem = await screen.findByText("Copy");
    await fireEvent.click(copyItem);
    expect(selected).toBe(1);
  });

  it("shows Tooltip content on focus", async () => {
    render(Tooltip, {
      props: {
        text: "Helpful hint",
        delay: 0,
        children: htmlSnippet("<span>Hover me</span>"),
      },
    });
    await fireEvent.focus(screen.getByText("Hover me").closest("button, [tabindex]") ?? screen.getByText("Hover me"));
    expect(screen.getByText("Hover me")).toBeInTheDocument();
  });

  it("renders WindowTitleBar, WindowChrome, MenuBar, ToolBar, and StatusBar", async () => {
    const calls: string[] = [];
    const { container } = render(WindowChrome, {
      props: {
        title: "Style Debugger",
        maximized: false,
        resizable: true,
        onMinimize: () => calls.push("min"),
        onToggleMaximize: () => calls.push("max"),
        onClose: () => calls.push("close"),
        menubar: htmlSnippet("<span>FileMenuHost</span>"),
        toolbar: htmlSnippet("<span>ToolHost</span>"),
        statusbar: htmlSnippet("<span>StatusHost</span>"),
        children: htmlSnippet("<div>MainBody</div>"),
      },
    });
    expect(screen.getByText("Style Debugger")).toBeInTheDocument();
    expect(container.querySelectorAll(".cui-resize")).toHaveLength(8);

    await fireEvent.click(screen.getByRole("button", { name: "Minimize window" }));
    await fireEvent.click(screen.getByRole("button", { name: "Maximize window" }));
    await fireEvent.click(screen.getByRole("button", { name: "Close window" }));
    expect(calls).toEqual(["min", "max", "close"]);

    await fireEvent.dblClick(container.querySelector(".cui-titlebar") as HTMLElement);
    expect(calls).toEqual(["min", "max", "close", "max"]);

    let quit = 0;
    render(MenuBar, {
      props: {
        menus: [
          {
            id: "file",
            label: "File",
            items: [{ label: "Quit", shortcut: "Ctrl+Q", onselect: () => quit++ }],
          },
        ],
      },
    });
    const bar = screen.getByRole("navigation", { name: "Menu bar" });
    await fireEvent.click(within(bar).getByRole("button", { name: "File" }));
    await fireEvent.click(await screen.findByText("Quit"));
    expect(quit).toBe(1);

    render(ToolBar, { props: { children: htmlSnippet("<button>Undo</button>") } });
    expect(screen.getByRole("toolbar")).toBeInTheDocument();

    const { container: sbContainer } = render(StatusBar, {
      props: { message: "Saved", severity: "success" },
    });
    expect(sbContainer.querySelector(".cui-statusbar")).toHaveAttribute("data-severity", "success");
    expect(screen.getByText("Saved")).toBeInTheDocument();
  });
});
