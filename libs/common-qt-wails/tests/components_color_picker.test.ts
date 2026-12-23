import { describe, expect, it } from "vitest";
import { fireEvent, render, screen, waitFor } from "@testing-library/svelte";
import ColorPickerDialog from "../src/lib/components/ColorPickerDialog.svelte";

const preview = () => document.querySelector(".cui-picker-preview") as HTMLElement;
const hexField = () => document.querySelector(".cui-picker-hex input") as HTMLInputElement;
const numberFields = () =>
  Array.from(document.querySelectorAll(".cui-spin__field")) as HTMLInputElement[];

describe("ColorPickerDialog", () => {
  it("seeds hue/sat/val, hex and preview from initialColor", async () => {
    render(ColorPickerDialog, { props: { open: true, initialColor: "#94b4ea" } });
    await screen.findByRole("dialog");

    expect(hexField().value).toBe("#94B4EA");
    expect(document.querySelector(".cui-picker-hex")).not.toBeNull();
    // Hue, Sat, Val — no Alpha row unless asked for.
    expect(numberFields()).toHaveLength(3);
    expect(document.querySelectorAll(".cui-picker-row")).toHaveLength(4);
    expect(preview().style.backgroundColor).toBe("rgb(148, 180, 234)");
  });

  it("applies palette wells, reports the picked hex and closes on OK", async () => {
    let picked: string | undefined;
    render(ColorPickerDialog, {
      props: {
        open: true,
        initialColor: "#94b4ea",
        showAlpha: true,
        onPick: (hex) => (picked = hex),
      },
    });
    await screen.findByRole("dialog");

    // Alpha adds a fourth number field and a fifth row.
    expect(numberFields()).toHaveLength(4);
    expect(document.querySelectorAll(".cui-picker-row")).toHaveLength(5);

    await fireEvent.click(screen.getByRole("button", { name: "Select colour #e08086" }));
    expect(hexField().value).toBe("#e08086");
    expect(preview().style.backgroundColor).toBe("rgb(224, 128, 134)");

    await fireEvent.click(screen.getByRole("button", { name: "OK" }));
    expect(picked).toBe("#E08086");
    await waitFor(() => expect(screen.queryByRole("dialog")).not.toBeInTheDocument());
  });

  it("parses typed hex and keeps the last valid preview when the text is invalid", async () => {
    render(ColorPickerDialog, { props: { open: true, initialColor: "#000000" } });
    await screen.findByRole("dialog");

    await fireEvent.input(hexField(), { target: { value: "#336699" } });
    const fields = numberFields();
    expect(fields).toHaveLength(3);
    const [hue, sat, val] = fields as [HTMLInputElement, HTMLInputElement, HTMLInputElement];
    // The Sat field shows its "%" suffix in the input, like a Qt spin box.
    expect(parseFloat(hue.value)).toBe(210);
    expect(parseFloat(sat.value)).toBe(67);
    expect(parseFloat(val.value)).toBe(60);
    expect(preview().style.backgroundColor).toBe("rgb(51, 102, 153)");

    await fireEvent.input(hexField(), { target: { value: "not-a-colour" } });
    expect(hexField().value).toBe("not-a-colour");
    expect(preview().style.backgroundColor).toBe("rgb(51, 102, 153)");
  });

  it("closes on Cancel without reporting a colour", async () => {
    let picks = 0;
    render(ColorPickerDialog, { props: { open: true, onPick: () => picks++ } });
    await screen.findByRole("dialog");

    await fireEvent.click(screen.getByRole("button", { name: "Cancel" }));
    await waitFor(() => expect(screen.queryByRole("dialog")).not.toBeInTheDocument());
    expect(picks).toBe(0);
  });
});
