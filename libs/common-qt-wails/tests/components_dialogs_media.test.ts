import { afterEach, describe, expect, it, vi } from "vitest";
import { createRawSnippet } from "svelte";
import { fireEvent, render, screen, waitFor, within } from "@testing-library/svelte";
import Dialog from "../src/lib/components/Dialog.svelte";
import Toast from "../src/lib/components/Toast.svelte";
import ToastStack from "../src/lib/components/ToastStack.svelte";
import UndoToast from "../src/lib/components/UndoToast.svelte";
import ErrorToast from "../src/lib/components/ErrorToast.svelte";
import ErrorDetailsDialog from "../src/lib/components/ErrorDetailsDialog.svelte";
import IssuesDialog from "../src/lib/components/IssuesDialog.svelte";
import PreviewDialog from "../src/lib/components/PreviewDialog.svelte";
import ShortcutHelpDialog from "../src/lib/components/ShortcutHelpDialog.svelte";
import SettingsDialogBase from "../src/lib/components/SettingsDialogBase.svelte";
import UiScaleSelector from "../src/lib/components/UiScaleSelector.svelte";
import UiSettingsDialog from "../src/lib/components/UiSettingsDialog.svelte";
import SelectionPopupBox from "../src/lib/components/SelectionPopupBox.svelte";
import TagPopupBox from "../src/lib/components/TagPopupBox.svelte";
import TagChipEditor from "../src/lib/components/TagChipEditor.svelte";
import CodeTextEdit from "../src/lib/components/CodeTextEdit.svelte";
import FindBar from "../src/lib/components/FindBar.svelte";
import FilePreviewPane from "../src/lib/components/FilePreviewPane.svelte";
import EqualizerButton from "../src/lib/components/EqualizerButton.svelte";
import EqualizerPanel from "../src/lib/components/EqualizerPanel.svelte";
import EffectSliderPopover from "../src/lib/components/EffectSliderPopover.svelte";
import WaveformBar from "../src/lib/components/WaveformBar.svelte";
import HeatmapGrid from "../src/lib/components/HeatmapGrid.svelte";
import MediaCard from "../src/lib/components/MediaCard.svelte";
import MediaHeaderPanel from "../src/lib/components/MediaHeaderPanel.svelte";

const htmlSnippet = (html: string) =>
  createRawSnippet(() => ({ render: () => html }));

afterEach(() => {
  vi.useRealTimers();
});

describe("Dialogs and Toasts", () => {
  it("opens Dialog and notifies onOpenChange when closed", async () => {
    let nextOpen = true;
    render(Dialog, {
      props: {
        open: true,
        title: "Confirm",
        description: "Proceed?",
        onOpenChange: (v) => (nextOpen = v),
      },
    });
    expect(await screen.findByRole("dialog")).toBeInTheDocument();
    await fireEvent.click(screen.getByRole("button", { name: "Close dialog" }));
    expect(nextOpen).toBe(false);
  });

  it("auto-dismisses Toast on timeout and renders inside ToastStack", async () => {
    vi.useFakeTimers();
    let dismissed = 0;
    render(ToastStack, {
      props: { children: htmlSnippet("<span>Stack host</span>") },
    });
    expect(screen.getByText("Stack host")).toBeInTheDocument();

    render(Toast, {
      props: {
        heading: "Saved",
        body: "All good",
        severity: "success",
        timeout: 500,
        ondismiss: () => dismissed++,
      },
    });
    expect(screen.getByRole("status")).toBeInTheDocument();
    vi.advanceTimersByTime(500);
    expect(dismissed).toBe(1);
  });

  it("triggers UndoToast undo and ErrorToast click", async () => {
    let undone = 0;
    let dismissed = 0;
    render(UndoToast, {
      props: {
        title: "item.mkv",
        onUndo: () => undone++,
        onDismiss: () => dismissed++,
      },
    });
    await fireEvent.click(screen.getByRole("button", { name: "Undo" }));
    expect(undone).toBe(1);
    expect(dismissed).toBe(1);

    let clickedMsg = "";
    render(ErrorToast, {
      props: {
        error: {
          httpStatus: 500,
          endpoint: "/api",
          method: "GET",
          errorCode: "ERR",
          message: "Boom",
          rawResponse: "{}",
        },
        onclick: (err) => (clickedMsg = err.message),
      },
    });
    await fireEvent.click(screen.getByRole("button", { name: "Boom" }));
    expect(clickedMsg).toBe("Boom");
  });

  it("copies full report from ErrorDetailsDialog", async () => {
    let copied = "";
    render(ErrorDetailsDialog, {
      props: {
        open: true,
        error: {
          httpStatus: 404,
          endpoint: "/items/1",
          method: "GET",
          errorCode: "NOT_FOUND",
          message: "Missing",
          rawResponse: "{\"detail\":\"nope\"}",
        },
        onCopy: (report) => (copied = report),
      },
    });
    await screen.findByRole("dialog");
    await fireEvent.click(screen.getByRole("button", { name: "Copy Full Error Report" }));
    expect(copied).toContain("HTTP 404");
    expect(copied).toContain("NOT_FOUND");
  });

  it("sorts errors first in IssuesDialog and invokes Copy All / Dismiss", async () => {
    let copied = "";
    let dismissed = 0;
    render(IssuesDialog, {
      props: {
        open: true,
        issues: [
          { key: "w", severity: "warning", summary: "Warn", detail: "W detail", count: 1, lastSeen: "t1" },
          { key: "e", severity: "error", summary: "Err", detail: "E detail", count: 2, lastSeen: "t2" },
        ],
        onCopyAll: (r) => (copied = r),
        onDismissAll: () => dismissed++,
      },
    });
    const dialog = await screen.findByRole("dialog");
    const rows = dialog.querySelectorAll(".cui-issue-row");
    expect(rows[0]).toHaveTextContent("Err");
    await fireEvent.click(within(dialog).getByRole("button", { name: "Copy All" }));
    expect(copied).toContain("[Error] Err (x2)");
    await fireEvent.click(within(dialog).getByRole("button", { name: "Dismiss" }));
    expect(dismissed).toBe(1);
  });

  it("closes PreviewDialog on Escape and opens ShortcutHelpDialog", async () => {
    render(PreviewDialog, { props: { open: true, title: "Poster" } });
    expect(screen.getByText("Poster")).toBeInTheDocument();
    await fireEvent.keyDown(window, { key: "Escape" });
    expect(screen.queryByText("Poster")).not.toBeInTheDocument();

    render(ShortcutHelpDialog, {
      props: { open: true, entries: [{ keys: "Ctrl+S", description: "Save" }] },
    });
    expect(await screen.findByRole("dialog")).toBeInTheDocument();
    expect(screen.getByText("Ctrl+S")).toBeInTheDocument();
  });

  it("guards closing SettingsDialogBase on onSave result", async () => {
    let allowSave = false;
    render(SettingsDialogBase, {
      props: {
        open: true,
        title: "Settings",
        tabs: [{ value: "gen", label: "General" }],
        onSave: () => allowSave,
      },
    });
    await screen.findByRole("dialog");
    await fireEvent.click(screen.getByRole("button", { name: "Save" }));
    expect(screen.getByRole("dialog")).toBeInTheDocument();

    allowSave = true;
    await fireEvent.click(screen.getByRole("button", { name: "Save" }));
    await waitFor(() => expect(screen.queryByRole("dialog")).not.toBeInTheDocument());
  });

  it("renders UiScaleSelector and saves UiSettingsDialog", async () => {
    let reported = 0;
    render(UiScaleSelector, { props: { percent: 125, onchange: (v) => (reported = v) } });
    expect(reported).toBe(125);

    let saved = 0;
    render(UiSettingsDialog, {
      props: {
        open: true,
        percent: 150,
        onSave: (p) => {
          saved = p;
          return true;
        },
      },
    });
    await screen.findByRole("dialog");
    await fireEvent.click(screen.getByRole("button", { name: "Save" }));
    expect(saved).toBe(150);
  });
});

describe("Popups and TagChipEditor", () => {
  it("filters and selects items in SelectionPopupBox and TagPopupBox", async () => {
    let selection: string[] = [];
    render(SelectionPopupBox, {
      props: {
        items: ["Alpha", "Beta", "Gamma"],
        selected: ["Beta"],
        showClearOption: true,
        onSelectionChanged: (s) => (selection = s),
      },
    });
    await fireEvent.click(screen.getByRole("button", { name: "Alpha" }));
    expect(selection).toEqual(["Beta", "Alpha"]);
    await fireEvent.click(screen.getByRole("button", { name: "All" }));
    expect(selection).toEqual([]);

    let tags: string[] = [];
    render(TagPopupBox, {
      props: {
        availableTags: ["core", "ui"],
        selectedTags: ["UI"],
        onTagsChanged: (t) => (tags = t),
      },
    });
    await fireEvent.click(screen.getByRole("button", { name: "CORE" }));
    expect(tags).toEqual(["UI", "CORE"]);
  });

  it("adds custom tags, prevents duplicates, and supports undo in TagChipEditor", async () => {
    let tags: string[] = [];
    const { container } = render(TagChipEditor, {
      props: {
        tags: ["initial"],
        allowCustomTags: true,
        suggestions: ["EXTRA"],
        onTagsChanged: (next) => (tags = next),
      },
    });
    const input = screen.getByPlaceholderText("Add tag…");
    await fireEvent.input(input, { target: { value: "custom,initial" } });
    expect(tags).toEqual(["initial", "custom"]);

    const editor = container.querySelector("[data-cui-component='TagChipEditor']") as HTMLElement;
    await fireEvent.keyDown(editor, { key: "z", ctrlKey: true });
    expect(tags).toEqual(["initial"]);
  });
});

describe("CodeTextEdit, FindBar, and FilePreviewPane", () => {
  it("opens FindBar on Ctrl+F and steps through matches", async () => {
    const { container } = render(CodeTextEdit, {
      props: { value: "alpha\nbeta\nalpha", readonly: true },
    });
    const host = container.querySelector("[data-cui-component='CodeTextEdit']") as HTMLElement;
    await fireEvent.keyDown(host, { key: "f", ctrlKey: true });

    const findInput = screen.getByPlaceholderText("Find");
    await fireEvent.input(findInput, { target: { value: "alpha" } });
    expect(screen.getByText("1/2")).toBeInTheDocument();
    await fireEvent.click(screen.getByRole("button", { name: "Next match" }));
    expect(screen.getByText("2/2")).toBeInTheDocument();
    await fireEvent.click(screen.getByRole("button", { name: "Close" }));
    expect(screen.queryByPlaceholderText("Find")).toBeNull();
  });

  it("supports standalone FindBar Shift+Enter and Escape", async () => {
    let prev = 0;
    let closed = 0;
    render(FindBar, {
      props: {
        open: true,
        query: "hi",
        matchCount: 0,
        onPrev: () => prev++,
        onClose: () => closed++,
      },
    });
    expect(screen.getByText("No results")).toBeInTheDocument();
    const input = screen.getByPlaceholderText("Find");
    await fireEvent.keyDown(input, { key: "Enter", shiftKey: true });
    expect(prev).toBe(1);
    await fireEvent.keyDown(input, { key: "Escape" });
    expect(closed).toBe(1);
  });

  it("renders FilePreviewPane text, image, and directory modes", async () => {
    let copied = "";
    const { rerender } = render(FilePreviewPane, {
      props: {
        mode: "text",
        title: "notes.txt",
        text: "hello world",
        onCopy: (t) => (copied = t),
      },
    });
    await fireEvent.click(screen.getByRole("button", { name: "Copy text" }));
    expect(copied).toBe("hello world");

    await rerender({
      mode: "directory",
      title: "src",
      directoryNodes: [{ id: "f1", name: "main.ts" }],
    });
    expect(screen.getByText("main.ts")).toBeInTheDocument();
  });
});

describe("Media and Audio Components", () => {
  it("drives EqualizerButton, EffectSliderPopover, and EqualizerPanel", async () => {
    render(EqualizerButton, { props: { active: true } });
    expect(screen.getByRole("button", { name: "Equalizer" }).querySelector(".cui-button__change")).not.toBeNull();

    render(EffectSliderPopover, { props: { value: 12, min: -50, max: 50, signedValue: true } });
    expect(screen.getByText("+12%")).toBeInTheDocument();

    let changes = 0;
    let downloads = 0;
    render(EqualizerPanel, {
      props: {
        onEffectsChanged: () => changes++,
        onDownloadRequested: () => downloads++,
      },
    });
    await fireEvent.click(screen.getByRole("button", { name: "Reset" }));
    expect(changes).toBe(1);
    await fireEvent.click(screen.getByRole("button", { name: "Tempo" }));
    expect(screen.getByText("100%")).toBeInTheDocument();
    await fireEvent.click(screen.getByTitle("Download processed copy"));
    expect(downloads).toBe(1);
  });

  it("seeks WaveformBar via keyboard and clicks HeatmapGrid cells", async () => {
    let seekMs = 0;
    render(WaveformBar, {
      props: {
        durationMs: 60000,
        positionMs: 10000,
        onSeek: (ms) => (seekMs = ms),
      },
    });
    const slider = screen.getByRole("slider", { name: "Waveform seek bar" });
    await fireEvent.keyDown(slider, { key: "ArrowRight" });
    expect(seekMs).toBe(15000);

    let pickedVal = 0;
    render(HeatmapGrid, {
      props: {
        rowHeaders: ["S1"],
        colHeaders: ["E1", "E2"],
        cells: [
          { row: 0, col: 0, value: 8.5 },
          { row: 0, col: 1, value: 9.2 },
        ],
        onCellClick: (cell) => (pickedVal = cell.value),
      },
    });
    await fireEvent.click(screen.getByRole("button", { name: "9.2" }));
    expect(pickedVal).toBe(9.2);
  });

  it("renders MediaCard and MediaHeaderPanel", async () => {
    let cardClicks = 0;
    render(MediaCard, {
      props: {
        scorePercent: 87,
        onclick: () => cardClicks++,
        children: htmlSnippet("<span>Title</span>"),
      },
    });
    expect(screen.getByText("87%")).toBeInTheDocument();
    await fireEvent.click(screen.getByRole("button", { name: /87%/ }));
    expect(cardClicks).toBe(1);

    let posterClicks = 0;
    const { container } = render(MediaHeaderPanel, {
      props: {
        layout: "above",
        synopsis: "Plot summary",
        scorePercent: 92,
        onPosterClick: () => posterClicks++,
      },
    });
    expect(container.querySelector(".cui-media-header")).toHaveAttribute("data-layout", "above");
    expect(screen.getByText("92%")).toBeInTheDocument();
    await fireEvent.click(container.querySelector(".cui-media-hdr-poster") as HTMLElement);
    expect(posterClicks).toBe(1);
  });
});
