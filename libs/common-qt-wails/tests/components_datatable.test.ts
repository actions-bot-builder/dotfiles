import { describe, expect, it } from "vitest";
import { fireEvent, render, screen, within } from "@testing-library/svelte";
import DataTable, { type TableColumn } from "../src/lib/components/DataTable.svelte";

describe("DataTable sorting and inline editing", () => {
  const makeRows = () => [
    { id: "r1", title: "Gamma", score: 10, status: "Ready", duration: "03:20" },
    { id: "r2", title: "Alpha", score: 2, status: "Missing", duration: "01:05" },
    { id: "r3", title: "Beta", score: 9, status: "Synced", duration: "02:10" },
  ];

  const parseSeconds = (s: string) => {
    const [m, sec] = s.split(":").map(Number);
    return (m ?? 0) * 60 + (sec ?? 0);
  };

  const columns: TableColumn[] = [
    { key: "title", header: "Title", editable: true, editorType: "text" },
    {
      key: "score",
      header: "Score",
      align: "end",
      editable: true,
      editorType: "number",
      sortFn: (a, b) => Number(a.score) - Number(b.score),
    },
    {
      key: "status",
      header: "Status",
      editable: true,
      editorType: "select",
      alwaysEdit: true,
      editorOptions: ["Ready", "Synced", "Missing", "New"],
    },
    {
      key: "duration",
      header: "Length",
      sortFn: (a, b) => parseSeconds(String(a.duration)) - parseSeconds(String(b.duration)),
    },
  ];

  it("sorts with default column sort and custom per-column sortFn", async () => {
    const { container } = render(DataTable, {
      props: { rows: makeRows(), columns, height: "400px" },
    });

    const rowTitles = () =>
      Array.from(container.querySelectorAll(".cui-table__row")).map(
        (r) => r.querySelectorAll(".cui-table__cell")[0]?.textContent?.trim(),
      );

    expect(rowTitles()).toEqual(["Gamma", "Alpha", "Beta"]);

    // Default sorting on Title (ascending then descending)
    await fireEvent.click(screen.getByRole("button", { name: /Title/ }));
    expect(rowTitles()).toEqual(["Alpha", "Beta", "Gamma"]);
    await fireEvent.click(screen.getByRole("button", { name: /Title/ }));
    expect(rowTitles()).toEqual(["Gamma", "Beta", "Alpha"]);

    // Custom numeric sortFn on Score (2 < 9 < 10)
    await fireEvent.click(screen.getByRole("button", { name: /Score/ }));
    expect(rowTitles()).toEqual(["Alpha", "Beta", "Gamma"]);

    // Custom duration sortFn on Length (01:05 < 02:10 < 03:20)
    await fireEvent.click(screen.getByRole("button", { name: /Length/ }));
    expect(rowTitles()).toEqual(["Alpha", "Beta", "Gamma"]);
  });

  it("edits text cells on double-click, commits on Enter, and cancels on Escape", async () => {
    const edits: Array<{ id: string; key: string; value: unknown }> = [];
    const { container } = render(DataTable, {
      props: {
        rows: makeRows(),
        columns,
        height: "400px",
        onCellEdit: (row, key, value) => edits.push({ id: row.id, key, value }),
      },
    });

    const firstRow = container.querySelectorAll(".cui-table__row")[0] as HTMLElement;
    const titleCell = firstRow.querySelectorAll(".cui-table__cell")[0] as HTMLElement;
    await fireEvent.dblClick(titleCell);

    const input = within(titleCell).getByRole("textbox", { name: "Edit Title" }) as HTMLInputElement;
    await fireEvent.input(input, { target: { value: "Discarded" } });
    await fireEvent.keyDown(input, { key: "Escape" });
    expect(edits).toHaveLength(0);

    await fireEvent.dblClick(titleCell);
    const input2 = within(titleCell).getByRole("textbox", { name: "Edit Title" }) as HTMLInputElement;
    await fireEvent.input(input2, { target: { value: "Gamma Edited" } });
    await fireEvent.keyDown(input2, { key: "Enter" });
    expect(edits).toEqual([{ id: "r1", key: "title", value: "Gamma Edited" }]);
  });

  it("commits numeric edits and inline ComboBox status selections", async () => {
    const edits: Array<{ id: string; key: string; value: unknown }> = [];
    const { container } = render(DataTable, {
      props: {
        rows: makeRows(),
        columns,
        height: "400px",
        onCellEdit: (row, key, value) => edits.push({ id: row.id, key, value }),
      },
    });

    const firstRow = container.querySelectorAll(".cui-table__row")[0] as HTMLElement;
    const scoreCell = firstRow.querySelectorAll(".cui-table__cell")[1] as HTMLElement;
    await fireEvent.dblClick(scoreCell);
    const spin = within(scoreCell).getByRole("spinbutton", { name: "Edit Score" }) as HTMLInputElement;
    await fireEvent.input(spin, { target: { value: "7" } });
    await fireEvent.keyDown(spin, { key: "Enter" });
    expect(edits[0]).toEqual({ id: "r1", key: "score", value: 7 });

    const statusCombo = screen.getByRole("combobox", { name: "Status for r1" });
    await fireEvent.click(statusCombo);
    const option = await screen.findByRole("option", { name: "Synced" });
    await fireEvent.pointerDown(option);
    await fireEvent.pointerUp(option);
    await fireEvent.click(option);
    expect(edits[1]).toEqual({ id: "r1", key: "status", value: "Synced" });
  });
});
