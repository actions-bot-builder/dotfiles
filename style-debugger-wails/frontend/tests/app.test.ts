import { describe, expect, it, vi } from "vitest";
import { fireEvent, render, screen, waitFor, within } from "@testing-library/svelte";
import App from "../src/App.svelte";
import DialogsToastsPage from "../src/gallery/pages/DialogsToastsPage.svelte";
import ViewsDelegatesPage from "../src/gallery/pages/ViewsDelegatesPage.svelte";
import ComponentsPage from "../src/gallery/pages/ComponentsPage.svelte";
import ComponentMatrixPage from "../src/gallery/pages/ComponentMatrixPage.svelte";
import { bridge } from "../src/platform/bridge";

// The Tabs trigger selects on the pointer sequence, which a real browser sends
// before `click`; jsdom only produces the click when tests fire one event. Send
// the same sequence so the test exercises the trigger the way a user does.
async function selectTab(name: string | RegExp) {
  const tab = screen.getByRole("tab", { name });
  await fireEvent.pointerDown(tab);
  await fireEvent.pointerUp(tab);
  await fireEvent.click(tab);
}

describe("gallery shell", () => {
  it("renders frameless window chrome, menubar, toolbar, and all eight C++ tabs", async () => {
    const { container } = render(App);
    expect(container.querySelector("[data-cui-component='WindowTitleBar']")).not.toBeNull();
    expect(screen.getByText("Style Debugger")).toBeInTheDocument();
    expect(screen.getByRole("navigation", { name: "Menu bar" })).toBeInTheDocument();
    expect(screen.getByRole("toolbar")).toBeInTheDocument();
    expect(container.querySelector("[data-cui-component='StatusBar']")).not.toBeNull();

    const tabs = screen.getAllByRole("tab");
    expect(tabs).toHaveLength(8);
    expect(tabs[0]).toHaveAttribute("aria-selected", "true");
    // Pages are code-split, so the first one arrives after an async import.
    expect(await screen.findByText("QPushButton & SmallButton Variants")).toBeInTheDocument();
  });

  it("switches pages from the tab strip including Components and Component Matrix", async () => {
    render(App);
    await selectTab("Score Badges & Meters");
    expect(await screen.findByText("Score badges")).toBeInTheDocument();
    await waitFor(() =>
      expect(screen.queryByText("QPushButton & SmallButton Variants")).not.toBeInTheDocument(),
    );

    await selectTab("Components");
    expect(await screen.findByText("Suggested tags")).toBeInTheDocument();

    await selectTab("Component Matrix");
    expect(await screen.findByText(/configurations · 9 groups/)).toBeInTheDocument();
  });

  it("opens Theme editor from toolbar, Component Debug Tree from File menu, and adds Issues", async () => {
    render(App);
    await fireEvent.click(screen.getByRole("button", { name: "Theme editor" }));
    const themeDialog = await screen.findByRole("dialog");
    expect(themeDialog).toBeInTheDocument();
    await fireEvent.click(within(themeDialog).getByRole("button", { name: "Close dialog" }));

    const menubar = screen.getByRole("navigation", { name: "Menu bar" });
    await fireEvent.click(within(menubar).getByRole("button", { name: "File" }));
    await fireEvent.click(await screen.findByText("Component Debug Tree..."));
    const dbgDialog = await screen.findByRole("dialog");
    expect(dbgDialog).toBeInTheDocument();
    await fireEvent.click(within(dbgDialog).getByRole("button", { name: "Close dialog" }));

    await fireEvent.click(within(menubar).getByRole("button", { name: "Issues" }));
    await fireEvent.click(await screen.findByText("Add warning"));
    expect(await screen.findByRole("button", { name: "Issues (1)" })).toBeInTheDocument();
  });

  // The status line reads the Go service in the native window and the preview
  // fixtures in a browser; either way it must report a count, not stay blank.
  it("reports the model size in the status line", async () => {
    render(App);
    expect(await screen.findByText(/60 table rows/)).toBeInTheDocument();
  });
});

describe("views and delegates", () => {
  it("filters the list items from the search field", async () => {
    render(ViewsDelegatesPage);
    const field = screen.getByPlaceholderText("Filter items…");
    const spacer = () => document.querySelector(".cui-listview__spacer") as HTMLElement;
    // The virtualizer has no layout in jsdom, so the filtered item count is
    // observed through the spacer height (the six fixture rows total 364px).
    expect(spacer().style.height).toBe("364px");

    await fireEvent.input(field, { target: { value: "Catalog" } });
    await waitFor(() => expect(spacer().style.height).toBe("64px"));
  });

  it("expands and collapses a folder without changing the selection", async () => {
    render(ViewsDelegatesPage);
    const tree = await screen.findByRole("tree", { name: "Folders and items" });
    expect(within(tree).getByText("The Last Garden")).toBeInTheDocument();
    const shows = within(tree).getByText("Shows").closest("[role='treeitem']");

    await fireEvent.click(within(tree).getByRole("button", { name: "Collapse Shows" }));
    expect(within(tree).queryByText("The Last Garden")).not.toBeInTheDocument();
    expect(shows).not.toHaveAttribute("aria-selected", "true");

    await fireEvent.click(within(tree).getByRole("button", { name: "Expand Shows" }));
    expect(within(tree).getByText("The Last Garden")).toBeInTheDocument();
  });

  it("edits inline table cells in ViewsDelegatesPage", async () => {
    render(ViewsDelegatesPage);
    const statusCombo = await screen.findByRole("combobox", { name: "Status for tt01" });
    await fireEvent.click(statusCombo);
    const option = await screen.findByRole("option", { name: "Archived" });
    await fireEvent.pointerDown(option);
    await fireEvent.pointerUp(option);
    await fireEvent.click(option);
    await waitFor(() => expect(statusCombo).toHaveTextContent("Archived"));

    await fireEvent.dblClick(screen.getByText("Example Series A"));
    const input = screen.getByRole("textbox", { name: "Edit Title" });
    await fireEvent.input(input, { target: { value: "Example Series A (rewatch)" } });
    await fireEvent.keyDown(input, { key: "Enter" });
    expect(screen.getByText("Example Series A (rewatch)")).toBeInTheDocument();
  });
});

describe("dialogs and toasts", () => {
  it("posts a toast and dismisses it", async () => {
    render(DialogsToastsPage);
    const info = screen.getByRole("button", { name: "Info" });
    await fireEvent.click(info);

    const stack = document.querySelector(".cui-toast-stack") as HTMLElement;
    expect(within(stack).getByText("Unsaved changes")).toBeInTheDocument();

    await fireEvent.click(within(stack).getByRole("button", { name: "Dismiss" }));
    expect(within(stack).queryByText("Unsaved changes")).not.toBeInTheDocument();
  });

  it("opens its dialog and applies from the footer", async () => {
    render(DialogsToastsPage);
    await fireEvent.click(screen.getByRole("button", { name: "Confirm" }));

    const dialog = await screen.findByRole("dialog");
    expect(within(dialog).getByText("Apply theme?")).toBeInTheDocument();

    await fireEvent.click(within(dialog).getByRole("button", { name: "OK" }));
    await waitFor(() => expect(screen.queryByRole("dialog")).not.toBeInTheDocument());
  });

  it("opens desktop dialogs for issues and keyboard shortcuts", async () => {
    render(DialogsToastsPage);
    await fireEvent.click(screen.getByRole("button", { name: "Issues Dialog" }));
    const issuesDialog = await screen.findByRole("dialog");
    expect(within(issuesDialog).getByText("Issues")).toBeInTheDocument();
    await fireEvent.click(within(issuesDialog).getByRole("button", { name: "Dismiss" }));

    await fireEvent.click(screen.getByRole("button", { name: "Shortcuts" }));
    const shortcutsDialog = await screen.findByRole("dialog");
    expect(within(shortcutsDialog).getByText("Keyboard Shortcuts")).toBeInTheDocument();
    await fireEvent.click(within(shortcutsDialog).getAllByRole("button", { name: "Close" })[0]!);
  });
});

describe("theme and editor pages", () => {
  it("switches to Theme & Contrast and renders TagBadge preview", async () => {
    render(App);
    await selectTab("Theme & Contrast");
    expect(await screen.findByText("Live Theme Overrides")).toBeInTheDocument();
    expect(screen.getAllByText("ambient").length).toBeGreaterThanOrEqual(1);
  });

  it("switches to Editor & Syntax and renders CodeTextEdit", async () => {
    render(App);
    await selectTab("Editor & Syntax");
    expect(await screen.findByText(/Ctrl\+F for inline FindBar/)).toBeInTheDocument();
    expect(document.querySelector("[data-cui-component='CodeTextEdit']")).not.toBeNull();
  });
});

describe("window chrome, shortcuts, and navigation parity with C++", () => {
  it("triggers window actions from titlebar buttons and double-click maximize", async () => {
    const minSpy = vi.spyOn(bridge, "minimise").mockResolvedValue(undefined);
    const maxSpy = vi.spyOn(bridge, "toggleMaximise").mockResolvedValue(true);
    const closeSpy = vi.spyOn(bridge, "close").mockResolvedValue(undefined);

    const { container } = render(App);
    await fireEvent.click(screen.getByRole("button", { name: "Minimize window" }));
    expect(minSpy).toHaveBeenCalled();

    await fireEvent.click(screen.getByRole("button", { name: "Maximize window" }));
    expect(maxSpy).toHaveBeenCalled();

    const titlebar = container.querySelector(".cui-titlebar") as HTMLElement;
    await fireEvent.dblClick(titlebar);
    expect(maxSpy).toHaveBeenCalledTimes(2);

    await fireEvent.click(screen.getByRole("button", { name: "Close window" }));
    expect(closeSpy).toHaveBeenCalled();
  });

  it("handles Ctrl+Q and double-Escape window close shortcuts matching C++ EscapeHandler", async () => {
    const closeSpy = vi.spyOn(bridge, "close").mockResolvedValue(undefined);
    render(App);

    // Ctrl+Q closes immediately
    await fireEvent.keyDown(window, { key: "q", ctrlKey: true });
    expect(closeSpy).toHaveBeenCalledTimes(1);

    // Single Escape within 600ms primes, second Escape closes
    await fireEvent.keyDown(window, { key: "Escape" });
    expect(closeSpy).toHaveBeenCalledTimes(1);
    await fireEvent.keyDown(window, { key: "Escape" });
    expect(closeSpy).toHaveBeenCalledTimes(2);
  });

  it("executes File and Issues menu actions from the Menubar", async () => {
    const openUrlSpy = vi.spyOn(bridge, "openUrl").mockResolvedValue(undefined);
    render(App);

    const menubar = screen.getByRole("navigation", { name: "Menu bar" });
    await fireEvent.click(within(menubar).getByRole("button", { name: "File" }));
    await fireEvent.click(await screen.findByText("Open Qt Desktop Services Docs"));
    expect(openUrlSpy).toHaveBeenCalledWith("https://doc.qt.io/qt-6/qdesktopservices.html");

    await fireEvent.click(within(menubar).getByRole("button", { name: "Issues" }));
    await fireEvent.click(await screen.findByText("Add error"));
    expect(await screen.findByRole("button", { name: "Issues (1)" })).toBeInTheDocument();

    await fireEvent.click(within(menubar).getByRole("button", { name: "Issues" }));
    await fireEvent.click(await screen.findByText("Clear Issues"));
    expect(screen.queryByRole("button", { name: /Issues \(/ })).toBeNull();
  });

  it("provides tab navigation history undo and redo from toolbar buttons", async () => {
    render(App);
    expect(await screen.findByText("QPushButton & SmallButton Variants")).toBeInTheDocument();

    await selectTab("Components");
    expect(await screen.findByText("Suggested tags")).toBeInTheDocument();

    await selectTab("Component Matrix");
    expect(await screen.findByText(/configurations · 9 groups/)).toBeInTheDocument();

    // Toolbar Undo brings us back to Components. The menubar has an Edit >
    // Undo entry too, so scope the query to the toolbar.
    const toolbar = screen.getByRole("toolbar");
    await fireEvent.click(within(toolbar).getByRole("button", { name: /Undo/ }));
    expect(await screen.findByText("Suggested tags")).toBeInTheDocument();

    // Toolbar Redo brings us forward to Component Matrix
    await fireEvent.click(within(toolbar).getByRole("button", { name: /Redo/ }));
    expect(await screen.findByText(/configurations · 9 groups/)).toBeInTheDocument();
  });
});

describe("ComponentsPage and ComponentMatrixPage verification", () => {
  it("renders and interacts with MasterDetailView and auto-save in ComponentsPage", async () => {
    let statusReceived = "";
    render(ComponentsPage, {
      props: { onStatus: (msg) => (statusReceived = msg) },
    });
    // Qt opens the tab with no row selected and the placeholder detail. The
    // virtualized list has no layout in jsdom, so assert that initial state.
    expect(screen.getByText("Select a record")).toBeInTheDocument();
    const detail = screen.getByRole("textbox", { name: "Record detail" }) as HTMLTextAreaElement;
    expect(detail.value).toBe("");

    await fireEvent.click(screen.getByRole("button", { name: "Save now" }));
    expect(statusReceived).toBe("Note saved");

    await fireEvent.click(screen.getByRole("button", { name: "Success" }));
    expect(screen.getByText("Changes saved.")).toBeInTheDocument();
  });

  it("renders all nine groups in ComponentMatrixPage and opens modal dialogs", async () => {
    render(ComponentMatrixPage);
    expect(screen.getByText("Text inputs")).toBeInTheDocument();
    expect(screen.getByText("Search bars")).toBeInTheDocument();
    expect(screen.getByText("Buttons and chips")).toBeInTheDocument();
    expect(screen.getByText("Panels and popovers")).toBeInTheDocument();
    expect(screen.getByText("Lists, tables and tabs")).toBeInTheDocument();
    expect(screen.getByText("Cards, media and values")).toBeInTheDocument();
    expect(screen.getByText("Application chrome, Editors & Dialogs")).toBeInTheDocument();

    await fireEvent.click(screen.getByRole("button", { name: "ErrorDetailsDialog" }));
    const errDialog = await screen.findByRole("dialog");
    expect(errDialog).toBeInTheDocument();
    await fireEvent.click(within(errDialog).getByRole("button", { name: "Close dialog" }));
  });
});
