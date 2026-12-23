import { describe, expect, it } from "vitest";
import { createRawSnippet } from "svelte";
import { fireEvent, render, screen, waitFor, within } from "@testing-library/svelte";
import MenuBar from "../src/lib/components/MenuBar.svelte";
import WindowTitleBar from "../src/lib/components/WindowTitleBar.svelte";
import WindowChrome from "../src/lib/components/WindowChrome.svelte";
import ToolBar from "../src/lib/components/ToolBar.svelte";
import StatusBar from "../src/lib/components/StatusBar.svelte";

const htmlSnippet = (html: string) =>
  createRawSnippet(() => ({ render: () => html }));

describe("MenuBar", () => {
  let opened = 0;
  const menus = [
    {
      id: "file",
      label: "File",
      items: [
        { label: "Open", shortcut: "Ctrl+O", onselect: () => opened++ },
        { label: "Quit" },
      ],
    },
    { id: "edit", label: "Edit", items: [{ label: "Undo", shortcut: "Ctrl+Z" }] },
  ];

  it("opens a menu, runs the item callback and closes", async () => {
    opened = 0;
    render(MenuBar, { props: { menus } });
    const nav = screen.getByRole("navigation", { name: "Menu bar" });

    await fireEvent.click(within(nav).getByRole("button", { name: "File" }));
    await fireEvent.click(await screen.findByText("Open"));

    expect(opened).toBe(1);
    await waitFor(() => expect(screen.queryByText("Open")).not.toBeInTheDocument());
  });

  it("switches to the next menu with ArrowRight while a menu is open", async () => {
    render(MenuBar, { props: { menus } });
    const nav = screen.getByRole("navigation", { name: "Menu bar" });
    await fireEvent.click(within(nav).getByRole("button", { name: "File" }));

    const openItem = await screen.findByText("Open");
    await fireEvent.keyDown(openItem, { key: "ArrowRight" });

    expect(await screen.findByText("Undo")).toBeInTheDocument();
    // The first menu unmounts on the next presence tick, not synchronously.
    await waitFor(() => expect(screen.queryByText("Open")).not.toBeInTheDocument());
  });
});

describe("Window chrome and status widgets", () => {
  it("wires title bar minimize, maximize and close buttons plus double-click", async () => {
    let minimizes = 0;
    let toggles = 0;
    let closes = 0;
    render(WindowTitleBar, {
      props: {
        title: "Gallery",
        onMinimize: () => minimizes++,
        onToggleMaximize: () => toggles++,
        onClose: () => closes++,
      },
    });

    await fireEvent.click(screen.getByRole("button", { name: "Minimize window" }));
    await fireEvent.click(screen.getByRole("button", { name: "Maximize window" }));
    await fireEvent.click(screen.getByRole("button", { name: "Close window" }));
    await fireEvent.dblClick(screen.getByText("Gallery"));

    expect({ minimizes, toggles, closes }).toEqual({ minimizes: 1, toggles: 2, closes: 1 });
  });

  it("adds the development suffix only when requested", () => {
    render(WindowTitleBar, {
      props: { title: "Gallery", developmentBuild: true },
    });
    expect(screen.getByText("Gallery (DEVELOPMENT)")).toHaveAttribute(
      "title",
      "Gallery (DEVELOPMENT)",
    );

    render(WindowTitleBar, {
      props: { title: "Gallery (DEVELOPMENT)", developmentBuild: true },
    });
    render(WindowTitleBar, {
      props: { title: "Release", developmentBuild: false },
    });
    expect(screen.getByText("Release")).toBeInTheDocument();
  });

  it("renders chrome slots, resize handles, and the maximized state", async () => {
    const { container, rerender } = render(WindowChrome, {
      props: {
        title: "Gallery",
        menubar: htmlSnippet("<span>menubar slot</span>"),
        toolbar: htmlSnippet("<span>toolbar slot</span>"),
        statusbar: htmlSnippet("<span>status slot</span>"),
        children: htmlSnippet("<span>body slot</span>"),
      },
    });

    expect(screen.getByText("menubar slot")).toBeInTheDocument();
    expect(screen.getByText("toolbar slot")).toBeInTheDocument();
    expect(screen.getByText("status slot")).toBeInTheDocument();
    expect(screen.getByText("body slot")).toBeInTheDocument();
    expect(container.querySelectorAll(".cui-resize")).toHaveLength(8);

    await rerender({ maximized: true, title: "Gallery", resizable: true });
    expect(container.querySelector(".cui-window-chrome")).toHaveAttribute(
      "data-maximized",
      "true",
    );
    expect(container.querySelectorAll(".cui-resize")).toHaveLength(0);
    expect(screen.getByRole("button", { name: "Restore window" })).toBeInTheDocument();
  });

  it("renders ToolBar contents and StatusBar severity with a right slot", () => {
    render(ToolBar, {
      props: { children: htmlSnippet("<button type=\"button\">Play</button>") },
    });
    const toolbar = screen.getByRole("toolbar");
    expect(within(toolbar).getByRole("button", { name: "Play" })).toBeInTheDocument();

    render(StatusBar, {
      props: {
        message: "3 files skipped",
        severity: "warning",
        right: htmlSnippet("<span>42 ms</span>"),
      },
    });
    const status = document.querySelector(".cui-statusbar") as HTMLElement;
    expect(status).toHaveAttribute("data-severity", "warning");
    expect(screen.getByText("3 files skipped")).toBeInTheDocument();
    expect(screen.getByText("42 ms")).toBeInTheDocument();
  });
});
