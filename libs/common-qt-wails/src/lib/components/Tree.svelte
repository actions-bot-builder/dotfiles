<script lang="ts">
  import { Check, ChevronRight, File, Folder, FolderOpen } from "@lucide/svelte";

  export interface TreeNode {
    id: string;
    name: string;
    type?: string;
    columns?: string[];
    checkable?: boolean;
    checked?: boolean;
    path?: string;
    isDir?: boolean;
    children?: TreeNode[];
  }

  interface FlatNode {
    node: TreeNode;
    depth: number;
    expanded: boolean;
    hasChildren: boolean;
  }

  type Props = {
    nodes: TreeNode[];
    headers?: string[];
    selectedId?: string;
    expandedIds?: string[];
    checkable?: boolean;
    onSelect?: (node: TreeNode) => void;
    onActivate?: (node: TreeNode) => void;
    onToggle?: (node: TreeNode, expanded: boolean) => void;
    onCheckChange?: (node: TreeNode, checked: boolean) => void;
    label?: string;
  };

  let {
    nodes,
    headers = [],
    selectedId = $bindable(""),
    expandedIds = $bindable([]),
    checkable = false,
    onSelect,
    onActivate,
    onToggle,
    onCheckChange,
    label = "Tree",
  }: Props = $props();

  let expanded = $derived(new Set(expandedIds));
  // `nodes` is a caller-owned prop and is not necessarily deeply reactive, so a
  // click that only mutated `node.checked` would not repaint the checkbox.
  // Local overrides keep the tree's own state truthful until the caller sends
  // new nodes.
  let checkedOverrides = $state<Record<string, boolean>>({});

  function isChecked(node: TreeNode): boolean {
    return checkedOverrides[node.id] ?? node.checked ?? false;
  }

  let visible = $derived.by(() => {
    const out: FlatNode[] = [];
    const walk = (list: TreeNode[], depth: number) => {
      for (const node of list) {
        const hasChildren = Boolean(node.isDir) || (node.children?.length ?? 0) > 0;
        const open = expanded.has(node.id);
        out.push({ node, depth, expanded: open, hasChildren });
        if (hasChildren && open && node.children) {
          walk(node.children, depth + 1);
        }
      }
    };
    walk(nodes, 0);
    return out;
  });

  function toggle(node: TreeNode) {
    const open = !expanded.has(node.id);
    expandedIds = open
      ? [...expandedIds, node.id]
      : expandedIds.filter((id) => id !== node.id);
    onToggle?.(node, open);
  }
</script>

<div class="cui-panel cui-tree" data-cui-component="Tree" role="tree" aria-label={label}>
  {#if headers.length > 0}
    <div class="cui-tree__header">
      {#each headers as col, i (col)}
        <div
          class="cui-tree__hcell"
          style:flex={i < headers.length - 1 ? "0 0 100px" : "1 1 100px"}
        >
          {col}
        </div>
      {/each}
    </div>
  {/if}
  <div class="cui-tree__rows">
    {#each visible as entry (entry.node.id)}
      <div
        class="cui-tree__row"
        role="treeitem"
        aria-level={entry.depth + 1}
        aria-expanded={entry.hasChildren ? entry.expanded : undefined}
        aria-selected={entry.node.id === selectedId}
        data-selected={entry.node.id === selectedId}
        tabindex={entry.node.id === selectedId ? 0 : -1}
        onclick={() => {
          selectedId = entry.node.id;
          onSelect?.(entry.node);
        }}
        ondblclick={() => onActivate?.(entry.node)}
        onkeydown={(event) => {
          if (event.key === "ArrowRight" && entry.hasChildren && !entry.expanded) {
            event.preventDefault();
            toggle(entry.node);
          } else if (event.key === "ArrowLeft" && entry.hasChildren && entry.expanded) {
            event.preventDefault();
            toggle(entry.node);
          } else if (event.key === "Enter" || event.key === " ") {
            event.preventDefault();
            selectedId = entry.node.id;
            onSelect?.(entry.node);
            if (event.key === "Enter") {
              if (entry.hasChildren) toggle(entry.node);
              else onActivate?.(entry.node);
            }
          }
        }}
      >
        <div
          class="cui-tree__primary"
          style:flex={headers.length > 1 ? "0 0 100px" : headers.length > 0 ? "1 1 100px" : "1 1 auto"}
          style:padding-left="calc(var(--primitive-spacing-4) + {entry.depth} * var(--primitive-spacing-12))"
        >
          {#if entry.hasChildren}
            <button
              type="button"
              class="cui-tree__chevron"
              aria-label={entry.expanded ? `Collapse ${entry.node.name}` : `Expand ${entry.node.name}`}
              onclick={(event) => {
                event.stopPropagation();
                toggle(entry.node);
              }}
            >
              <ChevronRight class="cui-tree__glyph" data-expanded={entry.expanded} stroke-width={1.6} />
            </button>
          {:else}
            <span class="cui-tree__chevron cui-tree__leaf-line"></span>
          {/if}

          {#if checkable || entry.node.checkable}
            <button
              type="button"
              class="cui-tree__checkbox"
              aria-label="Toggle {entry.node.name}"
              data-checked={isChecked(entry.node) ? "true" : "false"}
              onclick={(event) => {
                event.stopPropagation();
                const next = !isChecked(entry.node);
                checkedOverrides = { ...checkedOverrides, [entry.node.id]: next };
                onCheckChange?.(entry.node, next);
              }}
            >
              {#if isChecked(entry.node)}
                <Check size={11} strokeWidth={2.2} />
              {/if}
            </button>
          {/if}

          {#if entry.hasChildren}
            {#if entry.expanded}
              <FolderOpen class="cui-tree__icon" stroke-width={1.5} />
            {:else}
              <Folder class="cui-tree__icon" stroke-width={1.5} />
            {/if}
          {:else}
            <File class="cui-tree__icon" stroke-width={1.5} />
          {/if}

          <span class="cui-tree__name">{entry.node.name}</span>
        </div>

        {#if entry.node.columns && entry.node.columns.length > 0}
          {#each entry.node.columns as val, idx (idx)}
            <span
              class="cui-tree__col"
              style:flex={idx < entry.node.columns.length - 1 ? "0 0 100px" : "1 1 100px"}
            >{val}</span>
          {/each}
        {:else if entry.node.type}
          <span class="cui-tree__meta">{entry.node.type}</span>
        {/if}
      </div>
    {/each}
  </div>
</div>

<style>
  .cui-tree {
    display: flex;
    flex-direction: column;
    min-height: 0;
    height: 100%;
    overflow: hidden;
  }

  .cui-tree__header {
    display: flex;
    flex-shrink: 0;
    height: var(--component-table-header-height);
    background: var(--component-table-header-bg);
    border-bottom: 1px solid var(--component-table-header-separator);
  }

  .cui-tree__hcell {
    display: flex;
    align-items: center;
    padding-inline: var(--component-table-cell-inset-horizontal);
    font-size: var(--semantic-font-size-xs);
    font-weight: var(--primitive-font-weight-semibold);
    color: var(--semantic-color-text-primary);
    border-right: 1px solid var(--semantic-color-border-artwork);
  }

  .cui-tree__hcell:last-child {
    border-right: none;
  }

  .cui-tree__rows {
    flex: 1 1 auto;
    overflow: auto;
    padding: 2px;
  }

  .cui-tree__row {
    display: flex;
    align-items: center;
    height: 26px;
    border-radius: var(--primitive-radius-xs);
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-base);
    outline: none;
    cursor: default;
  }

  .cui-tree__row:hover:not([data-selected="true"]) {
    background: var(--semantic-color-surface-elevated);
  }

  .cui-tree__row[data-selected="true"] {
    background: var(--semantic-color-surface-selection);
  }

  .cui-tree__row:focus-visible {
    outline: var(--component-button-focus-ring-width) solid
      var(--semantic-color-accent-primary);
    outline-offset: calc(-1 * var(--component-button-focus-ring-width));
  }

  .cui-tree__primary {
    display: flex;
    align-items: center;
    gap: var(--primitive-spacing-4);
    min-width: 0;
  }

  .cui-tree__chevron {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    flex: 0 0 auto;
    width: 14px;
    height: 14px;
    color: var(--semantic-color-text-secondary);
  }

  .cui-tree__leaf-line {
    position: relative;
  }

  .cui-tree__leaf-line::before {
    content: "";
    position: absolute;
    left: 6px;
    top: -5px;
    bottom: 6px;
    width: 1px;
    background: var(--semantic-color-border-subtle);
  }

  .cui-tree__leaf-line::after {
    content: "";
    position: absolute;
    left: 6px;
    top: 7px;
    right: 0;
    height: 1px;
    background: var(--semantic-color-border-subtle);
  }

  .cui-tree__checkbox {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    width: 14px;
    height: 14px;
    border-radius: 3px;
    border: 1px solid var(--semantic-color-border-default);
    background: var(--semantic-color-surface-default);
    color: var(--semantic-color-text-primary);
    flex-shrink: 0;
  }

  .cui-tree__checkbox[data-checked="true"] {
    background: var(--semantic-color-surface-selection);
    border-color: var(--semantic-color-accent-primary);
  }

  :global(.cui-tree__glyph) {
    width: 12px;
    height: 12px;
    transition: transform var(--primitive-motion-duration-branch)
      var(--primitive-motion-easing-out-cubic);
  }

  :global(.cui-tree__glyph[data-expanded="true"]) {
    transform: rotate(90deg);
  }

  :global(.cui-tree__icon) {
    flex: 0 0 auto;
    width: 14px;
    height: 14px;
    color: var(--semantic-color-text-accent);
  }

  .cui-tree__name {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .cui-tree__col {
    flex: 1 1 80px;
    padding-inline: var(--component-table-cell-inset-horizontal);
    font-size: var(--semantic-font-size-xs);
    color: var(--semantic-color-text-secondary);
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .cui-tree__meta {
    margin-left: auto;
    padding-right: var(--primitive-spacing-8);
    color: var(--semantic-color-text-dim);
    font-size: var(--semantic-font-size-xs);
  }
</style>
