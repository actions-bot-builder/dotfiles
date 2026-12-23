<script lang="ts">
  import { untrack } from "svelte";
  import { get } from "svelte/store";
  import { createVirtualizer } from "@tanstack/svelte-virtual";
  import { Play, Pin, Trash2 } from "@lucide/svelte";
  import { findHighlightSpans, type HighlightTerm } from "../utilities/color";

  export interface CardAction {
    id: number;
    tooltip: string;
    icon: "play" | "pin" | "remove";
  }

  export interface StandardListItem {
    id: string;
    title: string;
    subtitle?: string;
    trailingText?: string;
    headerTrailingText?: string;
    placeholderText?: string;
    thumbnailText?: string;
    thumbnailBg?: string;
    thumbnailSrc?: string;
    thumbnailSize?: { width: number; height: number };
    swatch?: string;
    isPinned?: boolean;
    isError?: boolean;
    borderDashed?: boolean;
    subtitleOnSecondLine?: boolean;
    height?: number;
    accentColor?: string;
    background?: string;
    border?: string;
    userData?: unknown;
  }

  type Props = {
    items: StandardListItem[];
    selectedIds?: Set<string>;
    activeId?: string;
    multiSelect?: boolean;
    viewMode?: "list" | "icon";
    highlightTerms?: HighlightTerm[];
    cardActions?: CardAction[];
    onSelect?: (item: StandardListItem, ids: Set<string>) => void;
    onActivate?: (item: StandardListItem) => void;
    onAction?: (item: StandardListItem, actionId: number) => void;
    class?: string;
  };

  let {
    items,
    selectedIds = $bindable(new Set<string>()),
    activeId = $bindable(""),
    multiSelect = false,
    viewMode = "list",
    highlightTerms = [],
    cardActions = [],
    onSelect,
    onActivate,
    onAction,
    class: className = "",
  }: Props = $props();

  let scrollEl = $state<HTMLDivElement | null>(null);
  let anchorIndex = $state(0);

  const virtualizer = createVirtualizer({
    count: untrack(() => items.length),
    getScrollElement: () => scrollEl,
    estimateSize: (index) => items[index]?.height ?? 48,
    getItemKey: (index) => items[index]?.id ?? index,
    initialRect: { width: 600, height: 320 },
    overscan: 6,
  });

  $effect(() => {
    get(virtualizer).setOptions({
      count: items.length,
      getScrollElement: () => scrollEl,
      estimateSize: (index) => items[index]?.height ?? 48,
    });
  });

  function handleRowClick(idx: number, item: StandardListItem, e: MouseEvent) {
    const next = new Set(multiSelect && (e.ctrlKey || e.metaKey) ? selectedIds : []);
    if (multiSelect && e.shiftKey) {
      const start = Math.min(anchorIndex, idx);
      const end = Math.max(anchorIndex, idx);
      for (let i = start; i <= end; i++) {
        const entry = items[i];
        if (entry) next.add(entry.id);
      }
    } else if (multiSelect && (e.ctrlKey || e.metaKey) && next.has(item.id)) {
      next.delete(item.id);
    } else {
      next.add(item.id);
      anchorIndex = idx;
    }
    selectedIds = next;
    activeId = item.id;
    onSelect?.(item, next);
  }

  function handleKeyDown(e: KeyboardEvent) {
    if (items.length === 0) return;
    const curIdx = Math.max(0, items.findIndex((i) => i.id === activeId));
    if (e.key === "ArrowDown") {
      e.preventDefault();
      const nextIdx = Math.min(items.length - 1, curIdx + 1);
      const next = items[nextIdx];
      if (next) {
        activeId = next.id;
        selectedIds = new Set([next.id]);
        onSelect?.(next, selectedIds);
        get(virtualizer).scrollToIndex(nextIdx);
      }
    } else if (e.key === "ArrowUp") {
      e.preventDefault();
      const prevIdx = Math.max(0, curIdx - 1);
      const prev = items[prevIdx];
      if (prev) {
        activeId = prev.id;
        selectedIds = new Set([prev.id]);
        onSelect?.(prev, selectedIds);
        get(virtualizer).scrollToIndex(prevIdx);
      }
    } else if (e.key === "Enter") {
      const current = items[curIdx];
      if (current) onActivate?.(current);
    }
  }

  function splitHighlighted(text: string): { chunk: string; hit: boolean }[] {
    const spans = findHighlightSpans(text, highlightTerms);
    if (spans.length === 0) return [{ chunk: text, hit: false }];
    const parts: { chunk: string; hit: boolean }[] = [];
    let cursor = 0;
    for (const span of spans) {
      if (span.start > cursor) {
        parts.push({ chunk: text.slice(cursor, span.start), hit: false });
      }
      parts.push({ chunk: text.slice(span.start, span.start + span.length), hit: true });
      cursor = span.start + span.length;
    }
    if (cursor < text.length) {
      parts.push({ chunk: text.slice(cursor), hit: false });
    }
    return parts;
  }
</script>

<!-- svelte-ignore a11y_no_noninteractive_tabindex -->
<div
  bind:this={scrollEl}
  class="cui-panel cui-listview {className}"
  data-cui-component="StandardListView"
  data-view-mode={viewMode}
  role="listbox"
  tabindex={0}
  aria-multiselectable={multiSelect}
  onkeydown={handleKeyDown}
>
  {#if viewMode === "icon"}
    <div class="cui-listview__grid">
      {#each items as item, idx (item.id)}
        {@const selected = selectedIds.has(item.id) || activeId === item.id}
        <!-- svelte-ignore a11y_click_events_have_key_events -->
        <div
          role="option"
          tabindex={selected ? 0 : -1}
          aria-selected={selected}
          class="cui-listview__grid-card"
          data-selected={selected}
          onclick={(e) => handleRowClick(idx, item, e)}
          ondblclick={() => onActivate?.(item)}
        >
          {#if item.thumbnailSize}
            <div
              class="cui-listview__thumb"
              style:width="{item.thumbnailSize.width}px"
              style:height="{item.thumbnailSize.height}px"
              style:background-color={item.thumbnailBg ?? "var(--semantic-color-surface-focused)"}
            >
              {item.thumbnailText ?? item.placeholderText ?? ""}
            </div>
          {/if}
          <div class="cui-listview__title">{item.title}</div>
        </div>
      {/each}
    </div>
  {:else}
    <div class="cui-listview__spacer" style:height="{$virtualizer.getTotalSize()}px">
      {#each $virtualizer.getVirtualItems() as vrow (vrow.key)}
        {@const item = items[vrow.index]}
        {#if item}
          {@const selected = selectedIds.has(item.id) || activeId === item.id}
          <!-- svelte-ignore a11y_click_events_have_key_events -->
          <div
            role="option"
            tabindex={selected ? 0 : -1}
            aria-selected={selected}
            class="cui-listview__row-outer"
            style:height="{vrow.size}px"
            style:transform="translateY({vrow.start}px)"
            onclick={(e) => handleRowClick(vrow.index, item, e)}
            ondblclick={() => onActivate?.(item)}
          >
            <div
              class="cui-listview__card"
              data-selected={selected}
              data-dashed={item.borderDashed ?? false}
              style:background-color={item.background}
              style:border-color={item.border}
            >
              {#if item.isPinned || item.accentColor}
                <span
                  class="cui-listview__accent"
                  style:background-color={item.accentColor ?? "var(--semantic-color-accent-warning)"}
                ></span>
              {/if}

              {#if item.swatch}
                <span class="cui-listview__swatch" style:background-color={item.swatch}></span>
              {:else if item.thumbnailSize}
                <span
                  class="cui-listview__thumb"
                  style:width="{item.thumbnailSize.width}px"
                  style:height="{item.thumbnailSize.height}px"
                  style:background-color={item.thumbnailBg ?? "var(--semantic-color-surface-focused)"}
                >
                  {#if item.thumbnailSrc}
                    <img src={item.thumbnailSrc} alt="" />
                  {:else}
                    {item.thumbnailText ?? item.placeholderText ?? ""}
                  {/if}
                </span>
              {/if}

              <div class="cui-listview__text">
                <div class="cui-listview__line1">
                  <span class="cui-listview__title" data-error={item.isError ?? false}>
                    {#each splitHighlighted(item.title) as part}
                      {#if part.hit}
                        <mark class="cui-listview__hl">{part.chunk}</mark>
                      {:else}
                        {part.chunk}
                      {/if}
                    {/each}
                  </span>
                  {#if !item.subtitleOnSecondLine && item.subtitle}
                    <span class="cui-listview__subtitle" data-selected={selected}>
                      {item.subtitle}
                    </span>
                  {/if}
                  {#if item.headerTrailingText}
                    <span class="cui-listview__trailing">{item.headerTrailingText}</span>
                  {/if}
                </div>
                {#if item.subtitleOnSecondLine && item.subtitle}
                  <div class="cui-listview__subtitle" data-selected={selected}>
                    {item.subtitle}
                  </div>
                {/if}
              </div>

              {#if item.trailingText}
                <span class="cui-listview__trailing">{item.trailingText}</span>
              {/if}

              {#if item.isPinned}
                <span class="cui-listview__pin" title="Pinned">
                  <Pin size={14} />
                </span>
              {/if}

              {#if cardActions.length > 0}
                <div class="cui-listview__actions">
                  {#each cardActions as action (action.id)}
                    <button
                      type="button"
                      class="cui-listview__action-btn"
                      title={action.tooltip}
                      onclick={(e) => {
                        e.stopPropagation();
                        onAction?.(item, action.id);
                      }}
                    >
                      {#if action.icon === "play"}
                        <Play size={13} />
                      {:else if action.icon === "pin"}
                        <Pin size={13} />
                      {:else}
                        <Trash2 size={13} />
                      {/if}
                    </button>
                  {/each}
                </div>
              {/if}
            </div>
          </div>
        {/if}
      {/each}
    </div>
  {/if}
</div>

<style>
  .cui-listview {
    position: relative;
    overflow-y: auto;
    height: 100%;
    min-height: 0;
    padding: 2px 0;
    outline: none;
  }

  .cui-listview__spacer {
    position: relative;
    width: 100%;
  }

  .cui-listview__row-outer {
    position: absolute;
    left: 0;
    right: 0;
    top: 0;
    padding: var(--component-list-card-inset-y) var(--component-list-card-inset-x);
  }

  .cui-listview__card {
    position: relative;
    display: flex;
    align-items: center;
    gap: var(--component-list-padding-horizontal);
    height: 100%;
    padding-inline: var(--component-list-padding-horizontal);
    border-radius: var(--component-list-card-radius);
    background: var(--semantic-color-surface-default);
    border: 1px solid transparent;
    cursor: pointer;
    overflow: hidden;
  }

  .cui-listview__card:hover:not([data-selected="true"]) {
    background: var(--semantic-color-surface-elevated);
  }

  .cui-listview__card[data-selected="true"] {
    background: var(--semantic-color-surface-selection);
  }

  .cui-listview__card[data-dashed="true"] {
    border-style: dashed;
    border-color: var(--semantic-color-border-default);
  }

  .cui-listview__accent {
    position: absolute;
    left: 0;
    top: 3px;
    bottom: 3px;
    width: var(--component-card-accent-stripe-width);
    border-radius: 1.5px;
  }

  .cui-listview__swatch {
    width: var(--component-list-swatch-size);
    height: var(--component-list-swatch-size);
    border-radius: var(--component-list-artwork-radius);
    border: 1px solid var(--component-list-artwork-border);
    flex-shrink: 0;
  }

  .cui-listview__thumb {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    border-radius: var(--component-list-artwork-radius);
    border: 1px solid var(--component-list-artwork-border);
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-2xs);
    font-weight: var(--primitive-font-weight-bold);
    overflow: hidden;
    flex-shrink: 0;
  }

  .cui-listview__thumb img {
    width: 100%;
    height: 100%;
    object-fit: cover;
  }

  .cui-listview__text {
    flex: 1 1 auto;
    min-width: 0;
    display: flex;
    flex-direction: column;
    justify-content: center;
    gap: 1px;
  }

  .cui-listview__line1 {
    display: flex;
    align-items: baseline;
    gap: 8px;
    min-width: 0;
  }

  .cui-listview__title {
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-base);
    font-weight: var(--primitive-font-weight-bold);
    white-space: nowrap;
    overflow: hidden;
    text-overflow: ellipsis;
  }

  .cui-listview__title[data-error="true"] {
    color: var(--semantic-color-accent-danger-hover);
  }

  .cui-listview__subtitle {
    color: var(--semantic-color-accent-primary);
    font-size: var(--semantic-font-size-xs);
    white-space: nowrap;
    overflow: hidden;
    text-overflow: ellipsis;
  }

  .cui-listview__subtitle[data-selected="true"] {
    color: var(--semantic-color-text-accent);
  }

  .cui-listview__trailing {
    color: var(--semantic-color-text-secondary);
    font-size: var(--semantic-font-size-xs);
    flex-shrink: 0;
  }

  .cui-listview__pin {
    display: inline-flex;
    color: var(--semantic-color-accent-warning);
    flex-shrink: 0;
  }

  .cui-listview__actions {
    display: inline-flex;
    align-items: center;
    gap: 4px;
    flex-shrink: 0;
  }

  .cui-listview__action-btn {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    width: 28px;
    height: 24px;
    border-radius: 3px;
    border: 1px solid var(--semantic-color-border-default);
    background: var(--semantic-color-surface-focused);
    color: var(--semantic-color-text-primary);
  }

  .cui-listview__action-btn:hover {
    background: var(--semantic-color-surface-selection);
    border-color: var(--semantic-color-accent-primary);
  }

  .cui-listview__grid {
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(110px, 1fr));
    gap: 6px;
    padding: 6px;
  }

  .cui-listview__grid-card {
    display: flex;
    flex-direction: column;
    align-items: center;
    gap: 4px;
    padding: 6px;
    border-radius: var(--component-list-card-radius);
    background: var(--semantic-color-surface-default);
    cursor: pointer;
  }

  .cui-listview__grid-card[data-selected="true"] {
    background: var(--semantic-color-surface-selection);
  }

  .cui-listview__hl {
    background: #ffeb3b;
    color: #000000;
  }
</style>
