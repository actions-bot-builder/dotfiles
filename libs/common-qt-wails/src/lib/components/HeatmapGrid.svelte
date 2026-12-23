<script module lang="ts">
  export interface HeatmapCell {
    row: number;
    col: number;
    value: number;
    tooltip?: string;
    displayText?: string;
    textColor?: string;
    borderColor?: string;
    dashedBorder?: boolean;
    selectable?: boolean;
    activatable?: boolean;
    userData?: unknown;
  }
</script>

<script lang="ts">
  import { contrastTextColor, mix } from "../utilities/color";
  import { themeColor, themeStore } from "../utilities/theme.svelte";

  type Props = {
    rowHeaders: string[];
    colHeaders: string[];
    cells: HeatmapCell[];
    transposed?: boolean;
    markedCoord?: { row: number; col: number } | null;
    markedColor?: string;
    onCellClick?: (cell: HeatmapCell) => void;
    onCellDoubleClick?: (cell: HeatmapCell) => void;
    class?: string;
  };

  let {
    rowHeaders,
    colHeaders,
    cells,
    transposed = false,
    markedCoord = null,
    markedColor = "",
    onCellClick,
    onCellDoubleClick,
    class: className = "",
  }: Props = $props();

  let selectedCoord = $state<{ row: number; col: number } | null>(null);

  const cellMap = $derived.by(() => {
    const map = new Map<string, HeatmapCell>();
    for (const c of cells) {
      map.set(`${c.row}:${c.col}`, c);
    }
    return map;
  });

  const valueRange = $derived.by(() => {
    let min = Infinity;
    let max = -Infinity;
    for (const c of cells) {
      if (Number.isFinite(c.value)) {
        min = Math.min(min, c.value);
        max = Math.max(max, c.value);
      }
    }
    return { min: Number.isFinite(min) ? min : 0, max: Number.isFinite(max) ? max : 1 };
  });

  const visualRows = $derived(transposed ? colHeaders : rowHeaders);
  const visualCols = $derived(transposed ? rowHeaders : colHeaders);

  function cellAt(vRow: number, vCol: number): HeatmapCell | undefined {
    const r = transposed ? vCol : vRow;
    const c = transposed ? vRow : vCol;
    return cellMap.get(`${r}:${c}`);
  }

  function fillFor(value: number): string {
    void themeStore.config;
    const span = valueRange.max - valueRange.min;
    const t = span > 0 && Number.isFinite(value) ? Math.max(0, Math.min(1, (value - valueRange.min) / span)) : 0.5;
    return mix(themeColor("Surface"), themeColor("Accent"), t);
  }
</script>

<div class="cui-panel cui-heatmap {className}" data-cui-component="HeatmapGrid">
  <div class="cui-heatmap-grid" style:grid-template-columns="100px repeat({visualCols.length}, 42px)">
    <div></div>
    {#each visualCols as colLabel, cIdx (colLabel)}
      {@const isMarked = transposed ? markedCoord?.row === cIdx : markedCoord?.col === cIdx}
      <div
        class="cui-heatmap-colhead"
        style:color={isMarked && markedColor ? markedColor : undefined}
      >
        {colLabel}
      </div>
    {/each}

    {#each visualRows as rowLabel, rIdx (rowLabel)}
      {@const isMarkedRow = transposed ? markedCoord?.col === rIdx : markedCoord?.row === rIdx}
      <div
        class="cui-heatmap-rowhead"
        style:color={isMarkedRow && markedColor ? markedColor : undefined}
      >
        {rowLabel}
      </div>
      {#each visualCols as _, cIdx}
        {@const entry = cellAt(rIdx, cIdx)}
        {#if entry}
          {@const bg = fillFor(entry.value)}
          {@const isMarkedCell = markedCoord?.row === entry.row && markedCoord?.col === entry.col}
          {@const isSelectedCell = selectedCoord?.row === entry.row && selectedCoord?.col === entry.col}
          <button
            type="button"
            class="cui-heatmap-cell"
            title={entry.tooltip ?? `${rowHeaders[entry.row]} / ${colHeaders[entry.col]}: ${entry.value}`}
            style:background-color={bg}
            style:color={entry.textColor ?? contrastTextColor(bg, themeColor("PrimaryText"), themeColor("TextOnAccent"))}
            style:border-color={isMarkedCell
              ? markedColor || themeColor("PrimaryText")
              : isSelectedCell
                ? themeColor("Accent")
                : entry.borderColor ?? "transparent"}
            style:border-width={isMarkedCell || isSelectedCell ? "2px" : "1px"}
            style:border-style={entry.dashedBorder ? "dashed" : "solid"}
            onclick={() => {
              if (entry.selectable !== false) selectedCoord = { row: entry.row, col: entry.col };
              onCellClick?.(entry);
            }}
            ondblclick={() => onCellDoubleClick?.(entry)}
          >
            {entry.displayText ?? String(entry.value)}
          </button>
        {:else}
          <div></div>
        {/if}
      {/each}
    {/each}
  </div>
</div>

<style>
  .cui-heatmap {
    padding: 8px;
    overflow: auto;
    width: fit-content;
    max-width: 100%;
  }

  .cui-heatmap-grid {
    display: grid;
    gap: 3px;
    align-items: center;
  }

  .cui-heatmap-colhead {
    height: 26px;
    display: flex;
    align-items: center;
    justify-content: center;
    font-size: var(--semantic-font-size-xs);
    color: var(--semantic-color-text-primary);
  }

  .cui-heatmap-rowhead {
    font-size: var(--semantic-font-size-xs);
    color: var(--semantic-color-text-primary);
    white-space: nowrap;
    overflow: hidden;
    text-overflow: ellipsis;
  }

  .cui-heatmap-cell {
    height: 24px;
    border-radius: 4px;
    font-size: var(--semantic-font-size-xs);
    font-weight: var(--primitive-font-weight-semibold);
  }

  .cui-heatmap-cell:hover {
    outline: 2px solid var(--semantic-color-text-primary);
    outline-offset: -2px;
  }
</style>
