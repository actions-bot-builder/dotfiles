import { describe, expect, it } from "vitest";
import { createRawSnippet } from "svelte";
import { fireEvent, render, screen, waitFor } from "@testing-library/svelte";
import MediaCard from "../src/lib/components/MediaCard.svelte";
import MediaHeaderPanel from "../src/lib/components/MediaHeaderPanel.svelte";
import TabBar from "../src/lib/components/TabBar.svelte";
import Tree, { type TreeNode } from "../src/lib/components/Tree.svelte";

const htmlSnippet = (html: string) =>
  createRawSnippet(() => ({ render: () => html }));

describe("MediaCard and MediaHeaderPanel", () => {
  it("reports clicks and Enter/Space activation and shows the score", async () => {
    let clicks = 0;
    render(MediaCard, {
      props: {
        posterBg: "#123456",
        scorePercent: 87,
        onclick: () => clicks++,
        children: htmlSnippet("<span>Album</span>"),
      },
    });

    const card = screen.getByRole("button");
    await fireEvent.click(card);
    await fireEvent.keyDown(card, { key: "Enter" });
    await fireEvent.keyDown(card, { key: " " });

    expect(clicks).toBe(3);
    expect(screen.getByText("Album")).toBeInTheDocument();
    expect(screen.getByText("87%")).toBeInTheDocument();
  });

  it("shows the synopsis, above layout and poster click on MediaHeaderPanel", async () => {
    let posterClicks = 0;
    const { container } = render(MediaHeaderPanel, {
      props: {
        layout: "above",
        posterPlaceholder: "No artwork",
        synopsis: "A short synopsis",
        scorePercent: 75,
        onPosterClick: () => posterClicks++,
      },
    });

    expect(container.querySelector(".cui-media-header")).toHaveAttribute(
      "data-layout",
      "above",
    );
    expect(screen.getByDisplayValue("A short synopsis")).toBeInTheDocument();
    expect(screen.getByText("75%")).toBeInTheDocument();

    await fireEvent.click(screen.getByRole("button", { name: /No artwork/ }));
    expect(posterClicks).toBe(1);
  });
});

describe("TabBar and Tree", () => {
  const tabs = [
    { value: "one", label: "One" },
    { value: "two", label: "Two" },
    { value: "three", label: "Three" },
  ];

  it("switches tabs with the arrow keys and renders the active panel", async () => {
    let current = "one";
    render(TabBar, {
      props: {
        tabs,
        onValueChange: (value: string) => (current = value),
        panel: createRawSnippet<[string]>((getValue) => ({
          render: () => `<span>panel ${getValue()}</span>`,
        })),
      },
    });

    const first = screen.getByRole("tab", { name: "One" });
    first.focus();
    await fireEvent.keyDown(first, { key: "ArrowRight" });

    await waitFor(() => expect(current).toBe("two"));
    expect(screen.getByText("panel two")).toBeInTheDocument();
  });

  it("expands folders, selects rows and checks nodes in Tree", async () => {
    const nodes: TreeNode[] = [
      {
        id: "root",
        name: "Library",
        isDir: true,
        children: [
          { id: "album", name: "Album", columns: ["2024"] },
          { id: "single", name: "Single", columns: ["2025"] },
        ],
      },
    ];
    let selected = "";
    let toggled = "";
    let checked: boolean | null = null;

    const { container } = render(Tree, {
      props: {
        nodes,
        headers: ["Name", "Year"],
        checkable: true,
        onSelect: (node: TreeNode) => (selected = node.id),
        onToggle: (node: TreeNode, open: boolean) => (toggled = `${node.id}:${open}`),
        onCheckChange: (_node: TreeNode, next: boolean) => (checked = next),
      },
    });

    expect(screen.queryByText("Album")).not.toBeInTheDocument();
    await fireEvent.click(screen.getByRole("button", { name: "Expand Library" }));
    expect(toggled).toBe("root:true");
    expect(screen.getByText("Album")).toBeInTheDocument();
    expect(screen.getByText("2024")).toBeInTheDocument();

    const albumRow = screen.getByText("Album").closest('[role="treeitem"]') as HTMLElement;
    await fireEvent.click(albumRow);
    expect(selected).toBe("album");
    expect(albumRow).toHaveAttribute("aria-selected", "true");

    await fireEvent.click(screen.getByRole("button", { name: "Toggle Album" }));
    expect(checked).toBe(true);
    expect(screen.getByRole("button", { name: "Toggle Album" })).toHaveAttribute(
      "data-checked",
      "true",
    );

    await fireEvent.keyDown(container.querySelector('[role="treeitem"]') as HTMLElement, {
      key: "ArrowLeft",
    });
    expect(toggled).toBe("root:false");
    await waitFor(() => expect(screen.queryByText("Album")).not.toBeInTheDocument());
  });
});
