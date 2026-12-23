import { describe, expect, it } from "vitest";
import { createRawSnippet } from "svelte";
import { fireEvent, render, screen } from "@testing-library/svelte";
import SmallButton from "../src/lib/components/SmallButton.svelte";
import BadgeButton from "../src/lib/components/BadgeButton.svelte";
import ComboBox from "../src/lib/components/ComboBox.svelte";
import NumberInput from "../src/lib/components/NumberInput.svelte";
import Slider from "../src/lib/components/Slider.svelte";
import KeySequenceEdit from "../src/lib/components/KeySequenceEdit.svelte";
import InlineLabelEdit from "../src/lib/components/InlineLabelEdit.svelte";
import ResizableTextEdit from "../src/lib/components/ResizableTextEdit.svelte";
import PathInputRow from "../src/lib/components/PathInputRow.svelte";
import PathListEditor from "../src/lib/components/PathListEditor.svelte";
import ColorSwatchButton from "../src/lib/components/ColorSwatchButton.svelte";
import ColorField from "../src/lib/components/ColorField.svelte";
import CommandLinkButton from "../src/lib/components/CommandLinkButton.svelte";

const textSnippet = (text: string) =>
  createRawSnippet(() => ({ render: () => `<span>${text}</span>` }));

describe("SmallButton and BadgeButton", () => {
  it("renders SmallButton with compact attribute and forwards clicks", async () => {
    let clicks = 0;
    render(SmallButton, {
      props: { children: textSnippet("Save"), onclick: () => clicks++ },
    });
    const btn = screen.getByRole("button", { name: "Save" });
    expect(btn).toHaveAttribute("data-compact", "true");
    await fireEvent.click(btn);
    expect(clicks).toBe(1);
  });

  it("shows pending change indicator dot on BadgeButton when changesPending is true", async () => {
    const { container, rerender } = render(BadgeButton, {
      props: { changesPending: true, children: textSnippet("Tempo") },
    });
    expect(container.querySelector(".cui-button__change")).not.toBeNull();
    await rerender({ changesPending: false, children: textSnippet("Tempo") });
    expect(container.querySelector(".cui-button__change")).toBeNull();
  });
});

describe("ComboBox", () => {
  it("selects an option from the dropdown and notifies onValueChange", async () => {
    let chosen = "";
    render(ComboBox, {
      props: {
        label: "Preset",
        value: "one",
        options: [
          { value: "one", label: "Option One" },
          { value: "two", label: "Option Two" },
        ],
        onValueChange: (val) => (chosen = val),
      },
    });
    await fireEvent.click(screen.getByRole("combobox", { name: "Preset" }));
    const option = await screen.findByRole("option", { name: "Option Two" });
    await fireEvent.pointerDown(option);
    await fireEvent.pointerUp(option);
    await fireEvent.click(option);
    expect(chosen).toBe("two");
  });

  it("supports editable text input", async () => {
    let current = "";
    render(ComboBox, {
      props: {
        label: "Editable",
        editable: true,
        options: ["Alpha", "Beta"],
        onValueChange: (val) => (current = val),
      },
    });
    const input = screen.getByRole("textbox", { name: "Editable" });
    await fireEvent.input(input, { target: { value: "Custom" } });
    expect(current).toBe("Custom");
  });
});

describe("NumberInput and Slider", () => {
  it("steps, clamps, and parses typed values in NumberInput", async () => {
    render(NumberInput, {
      props: { value: 10, min: 0, max: 12, step: 2, label: "Count", suffix: " px" },
    });
    const field = screen.getByRole("textbox", { name: "Count" }) as HTMLInputElement;
    expect(field.value).toBe("10 px");

    await fireEvent.click(screen.getByRole("button", { name: "Increment" }));
    expect(field.value).toBe("12 px");
    await fireEvent.click(screen.getByRole("button", { name: "Increment" }));
    expect(field.value).toBe("12 px");

    await fireEvent.keyDown(field, { key: "ArrowDown" });
    expect(field.value).toBe("10 px");

    await fireEvent.input(field, { target: { value: "4" } });
    await fireEvent.keyDown(field, { key: "Enter" });
    expect(field.value).toBe("4 px");
  });

  it("triggers onchange in NumberInput when value is incremented or committed", async () => {
    let changed = -1;
    render(NumberInput, {
      props: { value: 10, onchange: (v) => (changed = v) },
    });
    await fireEvent.click(screen.getByRole("button", { name: "Increment" }));
    expect(changed).toBe(11);
  });

  it("exposes slider role and vertical orientation", () => {
    const { container } = render(Slider, {
      props: { value: 0.5, min: 0, max: 1, vertical: true, label: "Gain" },
    });
    expect(screen.getByRole("slider", { name: "Gain" })).toHaveAttribute("aria-valuenow", "0.5");
    expect(container.querySelector(".cui-slider")).toHaveAttribute("data-vertical", "true");
  });
});

describe("KeySequenceEdit and InlineLabelEdit", () => {
  it("captures key combinations and ignores bare modifiers", async () => {
    render(KeySequenceEdit, { props: { value: "Ctrl+A" } });
    const input = screen.getByRole("textbox") as HTMLInputElement;
    await fireEvent.keyDown(input, { key: "Control", ctrlKey: true });
    expect(input.value).toBe("Ctrl+A");

    await fireEvent.keyDown(input, { key: "k", ctrlKey: true, shiftKey: true });
    expect(input.value).toBe("Ctrl+Shift+K");
  });

  it("enters edit mode on double click, commits on Enter, and cancels on Escape", async () => {
    let committed = "";
    render(InlineLabelEdit, {
      props: { value: "Initial", onFinished: (v) => (committed = v) },
    });
    const display = screen.getByRole("button");
    await fireEvent.dblClick(display);

    const edit = screen.getByRole("textbox") as HTMLInputElement;
    await fireEvent.input(edit, { target: { value: "Renamed" } });
    await fireEvent.keyDown(edit, { key: "Escape" });
    expect(screen.getByRole("button")).toHaveTextContent("Initial");

    await fireEvent.dblClick(screen.getByRole("button"));
    const edit2 = screen.getByRole("textbox") as HTMLInputElement;
    await fireEvent.input(edit2, { target: { value: "Final" } });
    await fireEvent.keyDown(edit2, { key: "Enter" });
    expect(committed).toBe("Final");
    expect(screen.getByRole("button")).toHaveTextContent("Final");
  });
});

describe("ResizableTextEdit", () => {
  it("renders title, hint, resizes via grip drag, and can hide grip", async () => {
    let latest = "";
    const { container, rerender } = render(ResizableTextEdit, {
      props: {
        title: "Notes",
        hint: "One per line",
        value: "line1",
        height: 100,
        onChange: (v) => (latest = v),
      },
    });
    expect(screen.getByText("Notes")).toBeInTheDocument();
    expect(screen.getByText("One per line")).toBeInTheDocument();
    const textarea = screen.getByRole("textbox") as HTMLTextAreaElement;
    await fireEvent.input(textarea, { target: { value: "line1\nline2" } });
    expect(latest).toBe("line1\nline2");

    const grip = container.querySelector(".cui-resize-grip") as HTMLElement;
    await fireEvent.pointerDown(grip, { button: 0, clientY: 100, pointerId: 1 });
    await fireEvent.pointerMove(grip, { clientY: 140, pointerId: 1 });
    await fireEvent.pointerUp(grip, { pointerId: 1 });
    expect(textarea.style.height).toBe("140px");

    await rerender({ gripVisible: false });
    expect(container.querySelector(".cui-resize-grip")).toBeNull();
  });
});

describe("PathInputRow and PathListEditor", () => {
  it("updates path from Browse callback and manual input", async () => {
    let updated = "";
    render(PathInputRow, {
      props: {
        path: "/old",
        onBrowse: async () => "/srv/media",
        onPathChanged: (p) => (updated = p),
      },
    });
    await fireEvent.click(screen.getByRole("button", { name: "Browse..." }));
    expect(updated).toBe("/srv/media");
    expect((screen.getByRole("textbox") as HTMLInputElement).value).toBe("/srv/media");
  });

  it("adds, validates, removes, and undoes path edits", async () => {
    let latest: string[] = [];
    const { container } = render(PathListEditor, {
      props: {
        title: "Watch folders",
        paths: ["/valid", "invalid"],
        onPathsChanged: (next) => (latest = next),
      },
    });
    const inputs = container.querySelectorAll("input");
    expect(inputs[0]).not.toHaveAttribute("aria-invalid", "true");
    expect(inputs[1]).toHaveAttribute("aria-invalid", "true");

    const addInput = screen.getByPlaceholderText(/Enter folder path/);
    await fireEvent.input(addInput, { target: { value: "~/Music" } });
    await fireEvent.click(screen.getByRole("button", { name: "Add folder" }));
    expect(latest).toEqual(["/valid", "invalid", "~/Music"]);

    await fireEvent.click(screen.getByRole("button", { name: "Remove invalid" }));
    expect(latest).toEqual(["/valid", "~/Music"]);

    const root = container.querySelector("[data-cui-component='PathListEditor']") as HTMLElement;
    await fireEvent.keyDown(root, { key: "z", ctrlKey: true });
    expect(latest).toEqual(["/valid", "invalid", "~/Music"]);
  });
});

describe("ColorSwatchButton, ColorField, and CommandLinkButton", () => {
  it("opens ColorPickerDialog from ColorSwatchButton and updates color", async () => {
    let picked = "";
    render(ColorSwatchButton, {
      props: {
        color: "#336699",
        showColorText: true,
        onColorChanged: (c) => (picked = c),
      },
    });
    const trigger = screen.getByRole("button", { name: "#336699" });
    await fireEvent.click(trigger);

    const dialog = await screen.findByRole("dialog");
    expect(dialog).toBeInTheDocument();
    await fireEvent.click(screen.getByRole("button", { name: "Select colour #94b4ea" }));
    await fireEvent.click(screen.getByRole("button", { name: "OK" }));
    expect(picked).toBe("#94B4EA");
  });

  it("parses hex colors and clears from ColorField", async () => {
    let latest = "";
    render(ColorField, {
      props: { color: "#112233", onColorChanged: (c) => (latest = c) },
    });
    const input = screen.getByRole("textbox") as HTMLInputElement;
    await fireEvent.input(input, { target: { value: "#abcdef" } });
    expect(latest).toBe("#ABCDEF");

    await fireEvent.click(screen.getByRole("button", { name: "Clear" }));
    expect(latest).toBe("");
    expect(input.value).toBe("");
  });

  it("renders CommandLinkButton title and description and handles clicks", async () => {
    let clicked = 0;
    render(CommandLinkButton, {
      props: {
        title: "Open Workspace",
        description: "Choose a local folder",
        onclick: () => clicked++,
      },
    });
    expect(screen.getByText("Choose a local folder")).toBeInTheDocument();
    await fireEvent.click(screen.getByRole("button", { name: /Open Workspace/ }));
    expect(clicked).toBe(1);
  });
});
