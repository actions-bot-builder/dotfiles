<script lang="ts">
  import { untrack, type Snippet } from "svelte";
  import { get } from "svelte/store";
  import {
    createTable,
    rowSelectionFeature,
    rowSortingFeature,
    tableFeatures,
    type ColumnDef,
    type RowSelectionState,
    type SortingState,
  } from "@tanstack/svelte-table";
  import { createVirtualizer } from "@tanstack/svelte-virtual";
  import { ArrowDown, ArrowUp, Check } from "@lucide/svelte";
  import ComboBox, { type ComboOption } from "./ComboBox.svelte";
  import { rowHeight as rowHeights } from "../utilities/metrics";
  import { themeStore } from "../utilities/theme.svelte";

  export type TableColumnType = "text" | "number" | "select";

  export interface TableColumn {
    key: string;
    header: string;
    width?: number;
    align?: "start" | "end" | "center";
    mono?: boolean;
    sortable?: boolean;
    fixedWidth?: number;
    /** Optional custom comparator; falls back to TanStack Table's default sort when omitted. */
    sortFn?: (a: Record<string, unknown>, b: Record<string, unknown>, columnId: string) => number;
    /** Enables inline editing for cells in this column. */
    editable?: boolean;
    editorType?: TableColumnType;
    editorOptions?: (ComboOption | string)[];
    /** Keep editor mounted inside the cell (e.g. inline status ComboBox delegate). */
    alwaysEdit?: boolean;
  }

  type Row = Record<string, unknown> & { id: string };

  type Props = {
    rows: Row[];
    columns: TableColumn[];
    selectedId?: string;
    onSelect?: (id: string) => void;
    onCellEdit?: (row: Row, key: string, value: unknown) => void;
    onSortChange?: (sorting: SortingState) => void;
    height?: string;
    rowHeightPx?: number;
    hoverHighlight?: boolean;
    dividerAfterRows?: number[];
    columnMenuEnabled?: boolean;
    cell?: Snippet<[{ row: Row; column: TableColumn; value: unknown; rowIndex: number }]>;
  };

  let {
    rows,
    columns,
    selectedId = $bindable(""),
    onSelect,
    onCellEdit,
    onSortChange,
    height = "100%",
    rowHeightPx,
    hoverHighlight = true,
    dividerAfterRows = [],
    columnMenuEnabled = true,
    cell,
  }: Props = $props();

  const features = tableFeatures({ rowSortingFeature, rowSelectionFeature });

  let sorting = $state<SortingState>([]);
  let selection = $state<RowSelectionState>({});
  let hiddenColumns = $state<Set<string>>(new Set());
  let headerMenuPos = $state<{ x: number; y: number } | null>(null);
  let editingCell = $state<{ rowId: string; key: string } | null>(null);
  let editDraft = $state("");
  let inlineInputEl = $state<HTMLInputElement | null>(null);

  const effectiveRowHeight = $derived(
    rowHeightPx ??
      (themeStore.config.table_row_height_px > 0
        ? themeStore.config.table_row_height_px
        : rowHeights.compact),
  );

  const sortedRows = $derived.by(() => {
    if (sorting.length === 0) return rows;
    const next = [...rows];
    next.sort((a, b) => {
      for (const sort of sorting) {
        const col = columns.find((c) => c.key === sort.id);
        if (!col) continue;
        let cmp = 0;
        if (col.sortFn) {
          cmp = col.sortFn(a, b, sort.id);
        } else {
          const va = a[sort.id];
          const vb = b[sort.id];
          if (va === vb) {
            cmp = 0;
          } else if (va == null) {
            cmp = -1;
          } else if (vb == null) {
            cmp = 1;
          } else if (typeof va === "number" && typeof vb === "number") {
            cmp = va - vb;
          } else {
            cmp = String(va).localeCompare(String(vb), undefined, {
              numeric: true,
              sensitivity: "base",
            });
          }
        }
        if (cmp !== 0) return sort.desc ? -cmp : cmp;
      }
      return 0;
    });
    return next;
  });

  const definitions: ColumnDef<typeof features, Row>[] = untrack(() =>
    columns.map((column) => ({
      id: column.key,
      accessorFn: (row: Row) => row[column.key] ?? "",
      header: column.header,
      enableSorting: column.sortable ?? true,
      sortDescFirst: false,
    })),
  );

  const table = createTable({
    features,
    columns: definitions,
    manualSorting: true,
    sortDescFirst: false,
    get data() {
      return sortedRows;
    },
    getRowId: (row) => row.id,
    state: {
      get sorting() {
        return sorting;
      },
      get rowSelection() {
        return selection;
      },
    },
    onSortingChange: (next) => {
      sorting = typeof next === "function" ? next(sorting) : next;
      onSortChange?.(sorting);
    },
    onRowSelectionChange: (next) => {
      selection = typeof next === "function" ? next(selection) : next;
      const first = Object.keys(selection).find((id) => selection[id] === true);
      selectedId = first ?? "";
      onSelect?.(selectedId);
    },
    enableRowSelection: true,
  });

  let scrollElement = $state<HTMLDivElement>();
  let modelRows = $derived(table.getRowModel().rows);
  let visibleColumns = $derived(
    table.getAllLeafColumns().filter((c) => !hiddenColumns.has(c.id)),
  );
  let dividerSet = $derived(new Set(dividerAfterRows));

  const observeViewportRect = (
    instance: { scrollElement: HTMLElement | null },
    cb: (rect: { width: number; height: number }) => void,
  ) => {
    const element = instance.scrollElement;
    if (!element) return;
    const report = () => {
      const rect = element.getBoundingClientRect();
      if (rect.width > 0 || rect.height > 0) {
        cb({ width: rect.width, height: rect.height });
      } else if (element.clientWidth > 0 || element.clientHeight > 0) {
        cb({ width: element.clientWidth, height: element.clientHeight });
      }
    };
    report();
    const observer = new ResizeObserver((entries) => {
      const box = entries[0]?.contentRect;
      if (box && (box.width > 0 || box.height > 0)) {
        cb({ width: box.width, height: box.height });
      } else {
        report();
      }
    });
    observer.observe(element);
    return () => observer.disconnect();
  };

  const virtualizer = createVirtualizer({
    count: untrack(() => modelRows.length),
    getScrollElement: () => scrollElement ?? null,
    estimateSize: () => effectiveRowHeight,
    getItemKey: (index) => modelRows[index]?.id ?? index,
    initialRect: { width: 800, height: 400 },
    observeElementRect: observeViewportRect,
    overscan: 5,
  });

  function startEdit(row: Row, column: TableColumn) {
    if (!column.editable) return;
    editingCell = { rowId: row.id, key: column.key };
    editDraft = String(row[column.key] ?? "");
    if (column.editorType !== "select") {
      queueMicrotask(() => {
        inlineInputEl?.focus();
        inlineInputEl?.select();
      });
    }
  }

  function commitEdit(row: Row, column: TableColumn, rawValue: string) {
    let next: unknown = rawValue;
    if (column.editorType === "number") {
      const parsed = Number(rawValue);
      if (!Number.isFinite(parsed)) {
        editingCell = null;
        return;
      }
      next = parsed;
    }
    onCellEdit?.(row, column.key, next);
    editingCell = null;
  }

  function cancelEdit() {
    editingCell = null;
  }

  $effect(() => {
    get(virtualizer).setOptions({
      count: modelRows.length,
      getScrollElement: () => scrollElement ?? null,
      estimateSize: () => effectiveRowHeight,
      getItemKey: (index) => modelRows[index]?.id ?? index,
      initialRect: { width: 800, height: 400 },
      observeElementRect: observeViewportRect,
    });
  });

  function ariaSort(columnId: string): "ascending" | "descending" | "none" {
    const current = sorting.find((entry) => entry.id === columnId);
    if (!current) return "none";
    return current.desc ? "descending" : "ascending";
  }

  function toggleColumnVisible(key: string) {
    const next = new Set(hiddenColumns);
    if (next.has(key)) {
      next.delete(key);
    } else if (visibleColumns.length > 1) {
      next.add(key);
    }
    hiddenColumns = next;
  }
</script>

<div class="cui-table" data-cui-component="DataTable" style:height>
  <div
    class="cui-table__header"
    role="row"
    tabindex={-1}
    oncontextmenu={(e) => {
      if (!columnMenuEnabled) return;
      e.preventDefault();
      headerMenuPos = { x: e.clientX, y: e.clientY };
    }}
  >
    {#each visibleColumns as column (column.id)}
      {@const definition = columns.find((entry) => entry.key === column.id)}
      <div
        class="cui-table__heading"
        role="columnheader"
        data-align={definition?.align ?? "start"}
        aria-sort={ariaSort(column.id)}
        style:flex={definition?.fixedWidth
          ? `0 0 ${definition.fixedWidth}px`
          : definition?.width
            ? `1 1 ${definition.width}px`
            : "1 1 120px"}
      >
        <button
          type="button"
          class="cui-table__sort-button"
          onclick={(event) => column.toggleSorting(undefined, event.shiftKey)}
        >
          <span>{definition?.header ?? column.id}</span>
          {#if ariaSort(column.id) === "ascending"}
            <ArrowUp class="cui-table__sort" stroke-width={1.6} />
          {:else if ariaSort(column.id) === "descending"}
            <ArrowDown class="cui-table__sort" stroke-width={1.6} />
          {/if}
        </button>
      </div>
    {/each}
  </div>

  <div class="cui-table__body" bind:this={scrollElement}>
    <div class="cui-table__spacer" style:height="{$virtualizer.getTotalSize()}px">
      {#each $virtualizer.getVirtualItems() as item (item.key)}
        {@const row = modelRows[item.index]}
        {#if row}
          <div
            class="cui-table__row"
            data-selected={row.id === selectedId}
            data-hoverable={hoverHighlight}
            data-divider={dividerSet.has(item.index)}
            style:transform="translateY({item.start}px)"
            style:height="{item.size}px"
            role="row"
            aria-selected={row.id === selectedId}
            tabindex="0"
            onclick={() => table.setRowSelection({ [row.id]: true })}
            onkeydown={(event) => {
              if (event.key === "Enter" || event.key === " ") {
                event.preventDefault();
                table.setRowSelection({ [row.id]: true });
              }
            }}
          >
            {#each visibleColumns as column (column.id)}
              {@const definition = columns.find((entry) => entry.key === column.id)}
              {@const isAlwaysEdit = Boolean(definition?.editable && definition?.alwaysEdit)}
              {@const isEditing = isAlwaysEdit || (editingCell?.rowId === row.id && editingCell?.key === column.id)}
              <!-- svelte-ignore a11y_no_static_element_interactions -->
              <span
                class="cui-table__cell"
                data-align={definition?.align ?? "start"}
                data-mono={definition?.mono ?? false}
                data-editable={definition?.editable ? "true" : "false"}
                data-editing={isEditing ? "true" : "false"}
                role="gridcell"
                tabindex={definition?.editable && !isAlwaysEdit ? 0 : -1}
                data-inline-editor={isEditing && definition?.editorType === "select"}
                style:flex={definition?.fixedWidth
                  ? `0 0 ${definition.fixedWidth}px`
                  : definition?.width
                    ? `1 1 ${definition.width}px`
                    : "1 1 120px"}
                ondblclick={(event) => {
                  if (definition?.editable && !isAlwaysEdit) {
                    event.stopPropagation();
                    startEdit(row.original, definition);
                  }
                }}
                onkeydown={(event) => {
                  if (definition?.editable && !isAlwaysEdit && !isEditing && (event.key === "F2" || event.key === "Enter")) {
                    event.preventDefault();
                    event.stopPropagation();
                    startEdit(row.original, definition);
                  }
                }}
              >
                {#if isEditing && definition}
                  {#if definition.editorType === "select"}
                    <!-- svelte-ignore a11y_click_events_have_key_events -->
                    <div
                      class="cui-table__inline-combo"
                      onclick={(event) => event.stopPropagation()}
                      onkeydown={(event) => event.stopPropagation()}
                    >
                      <ComboBox
                        inline
                        compact
                        label={`${definition.header} for ${row.id}`}
                        options={definition.editorOptions ?? []}
                        value={String(row.getValue(column.id) ?? "")}
                        onValueChange={(next) => commitEdit(row.original, definition, next)}
                      />
                    </div>
                  {:else}
                    <input
                      bind:this={inlineInputEl}
                      type={definition.editorType === "number" ? "number" : "text"}
                      class="cui-table__inline-input"
                      aria-label={`Edit ${definition.header}`}
                      bind:value={editDraft}
                      onclick={(event) => event.stopPropagation()}
                      onblur={() => {
                        if (editingCell?.rowId === row.id && editingCell?.key === column.id) {
                          commitEdit(row.original, definition, editDraft);
                        }
                      }}
                      onkeydown={(event) => {
                        event.stopPropagation();
                        if (event.key === "Enter") {
                          event.preventDefault();
                          commitEdit(row.original, definition, editDraft);
                        } else if (event.key === "Escape") {
                          event.preventDefault();
                          cancelEdit();
                        }
                      }}
                    />
                  {/if}
                {:else if cell && definition}
                  {@render cell({
                    row: row.original,
                    column: definition,
                    value: row.getValue(column.id),
                    rowIndex: item.index,
                  })}
                {:else}
                  {row.getValue(column.id)}
                {/if}
              </span>
            {/each}
          </div>
        {/if}
      {/each}
    </div>
  </div>
</div>

{#if headerMenuPos}
  <!-- svelte-ignore a11y_click_events_have_key_events -->
  <!-- svelte-ignore a11y_no_static_element_interactions -->
  <div class="cui-colmenu-backdrop" onclick={() => (headerMenuPos = null)}></div>
  <div class="cui-popover-frame cui-colmenu" style:left="{headerMenuPos.x}px" style:top="{headerMenuPos.y}px">
    <div class="cui-colmenu__section">Visible Columns</div>
    {#each columns as col (col.key)}
      {@const visible = !hiddenColumns.has(col.key)}
      <button
        type="button"
        class="cui-colmenu__item"
        disabled={visible && visibleColumns.length <= 1}
        onclick={() => toggleColumnVisible(col.key)}
      >
        <span class="cui-colmenu__check">
          {#if visible}
            <Check size={12} />
          {/if}
        </span>
        <span>{col.header}</span>
      </button>
    {/each}
    <div class="cui-colmenu__sep"></div>
    <button
      type="button"
      class="cui-colmenu__item"
      onclick={() => {
        hiddenColumns = new Set();
        sorting = [];
        headerMenuPos = null;
      }}
    >
      <span class="cui-colmenu__check"></span>
      <span>Reset Column Layout</span>
    </button>
  </div>
{/if}

<style>
  .cui-table {
    display: flex;
    flex-direction: column;
    min-height: 0;
    background: var(--semantic-color-surface-default);
    /* The Qt table frame is square; the panel radius token does not apply. */
    border-radius: 0;
    overflow: hidden;
  }

  .cui-table__header {
    display: flex;
    flex: 0 0 auto;
    height: var(--component-table-header-height);
    background: var(--component-table-header-bg);
    box-shadow: inset 0 2px 2px -1px rgba(255, 255, 255, 0.16);
    border-bottom: var(--semantic-geometry-border-width) solid
      var(--component-table-header-separator);
  }

  .cui-table__heading {
    display: flex;
    min-width: var(--component-table-min-section-size);
    overflow: hidden;
    border-right: 1px solid var(--semantic-color-border-artwork);
  }

  .cui-table__heading:last-child {
    border-right: none;
  }

  .cui-table__sort-button {
    display: flex;
    align-items: center;
    gap: var(--primitive-spacing-4);
    flex: 1 1 auto;
    min-width: 0;
    padding-inline: var(--component-table-cell-inset-horizontal);
    background: none;
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-xs);
    font-weight: var(--primitive-font-weight-semibold);
    text-align: left;
    overflow: hidden;
    white-space: nowrap;
  }

  .cui-table__heading[data-align="end"] .cui-table__sort-button {
    justify-content: flex-end;
  }

  .cui-table__heading[data-align="center"] .cui-table__sort-button {
    justify-content: center;
  }

  :global(.cui-table__sort) {
    width: 10px;
    height: 10px;
    color: var(--semantic-color-text-accent);
  }

  .cui-table__body {
    position: relative;
    flex: 1 1 auto;
    min-height: 0;
    overflow: auto;
  }

  .cui-table__spacer {
    position: relative;
    width: 100%;
  }

  .cui-table__row {
    position: absolute;
    top: 0;
    left: 0;
    right: 0;
    display: flex;
    align-items: center;
    /* Paint the hairline inside the fixed row height so cell content keeps
       the full row box instead of losing one pixel to a top-level border. */
    box-shadow: inset 0 calc(-1 * var(--semantic-geometry-border-width)) 0
      var(--semantic-color-border-subtle);
    outline: none;
  }

  .cui-table__row[data-divider="true"] {
    box-shadow:
      inset 0 -2px 0 var(--semantic-color-surface-elevated),
      0 2px 4px rgba(0, 0, 0, 0.16);
  }

  .cui-table__row[data-hoverable="true"]:hover:not([data-selected="true"]) {
    background: var(--semantic-color-surface-row-hover);
  }

  .cui-table__row[data-selected="true"] {
    background: var(--semantic-color-surface-selection);
  }

  .cui-table__row:focus-visible {
    outline: var(--component-button-focus-ring-width) solid
      var(--semantic-color-accent-primary);
    outline-offset: calc(-1 * var(--component-button-focus-ring-width));
  }

  /* The inline ComboBox paints the cell surface itself, edge to edge. The
     delegate's editor sits one pixel inside the cell on each side and two
     pixels above and below it. */
  .cui-table__cell[data-inline-editor="true"] {
    padding: 2px 1px;
  }

  .cui-table__cell {
    display: flex;
    align-items: center;
    min-width: var(--component-table-min-section-size);
    height: 100%;
    padding-inline: var(--component-table-cell-inset-horizontal);
    font-size: var(--semantic-font-size-base);
    color: var(--semantic-color-text-primary);
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .cui-table__cell[data-align="end"] {
    justify-content: flex-end;
    text-align: right;
  }

  .cui-table__cell[data-align="center"] {
    justify-content: center;
    text-align: center;
  }

  .cui-table__cell[data-mono="true"] {
    font-family: var(--primitive-font-family-mono);
    font-size: var(--semantic-geometry-code-font-px);
  }

  .cui-table__cell[data-editable="true"] {
    cursor: text;
  }

  .cui-table__cell[data-editing="true"] {
    padding-inline: 2px;
    overflow: visible;
  }

  /* The select delegate's editor owns the whole cell, so its inset wins over
     the text editor's two-pixel padding. */
  .cui-table__cell[data-editing="true"][data-inline-editor="true"] {
    padding: 2px 1px;
  }

  /* The closed combo is painted flat inside the cell, so it fills it exactly;
     the C++ delegate only grows its transient editor (cell + 2px) while open. */
  .cui-table__inline-combo {
    width: 100%;
    height: 100%;
  }

  /* QStyledItemDelegate's default geometry is the whole cell. */
  .cui-table__inline-input {
    width: 100%;
    height: 100%;
    padding-inline: var(--component-input-padding-horizontal-tight);
    border: 0;
    border-bottom: var(--component-input-underline-thickness-focused) solid
      var(--semantic-color-accent-primary);
    border-radius: var(--component-input-radius-compact);
    background: var(--semantic-color-surface-input);
    color: var(--semantic-color-text-primary);
    font: inherit;
    outline: none;
  }

  .cui-colmenu-backdrop {
    position: fixed;
    inset: 0;
    z-index: 440;
  }

  .cui-colmenu {
    position: fixed;
    z-index: 450;
    min-width: 170px;
    padding: 4px;
    display: flex;
    flex-direction: column;
    gap: 1px;
  }

  .cui-colmenu__section {
    padding: 4px 8px;
    font-size: var(--semantic-font-size-2xs);
    font-weight: var(--primitive-font-weight-bold);
    color: var(--semantic-color-text-secondary);
  }

  .cui-colmenu__item {
    display: flex;
    align-items: center;
    gap: 6px;
    height: var(--semantic-geometry-control-height-px);
    padding-inline: 6px;
    border-radius: var(--primitive-radius-xs);
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-xs);
    text-align: left;
  }

  .cui-colmenu__item:hover:not(:disabled) {
    background: var(--semantic-color-surface-selection);
  }

  .cui-colmenu__item:disabled {
    color: var(--semantic-color-text-dim);
  }

  .cui-colmenu__check {
    display: inline-flex;
    width: 14px;
    color: var(--semantic-color-accent-success-hover);
  }

  .cui-colmenu__sep {
    height: 1px;
    margin: 3px 4px;
    background: var(--semantic-color-border-default);
  }
</style>
