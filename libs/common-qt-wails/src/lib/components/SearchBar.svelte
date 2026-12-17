<script lang="ts">
  import { onDestroy } from "svelte";
  import { HelpCircle } from "@lucide/svelte";
  import TextInput from "./TextInput.svelte";
  import PopoverCard from "./PopoverCard.svelte";

  type Props = {
    value?: string;
    placeholder?: string;
    debounceMs?: number;
    grammarPrefixes?: string[];
    helpHtml?: string;
    historyEntries?: string[];
    compact?: boolean;
    onFilterChanged?: (query: string) => void;
    onReturn?: () => void;
    onDownArrow?: () => void;
    onUpArrow?: () => void;
    class?: string;
  };

  let {
    value = $bindable(""),
    placeholder = "Search…",
    debounceMs = 120,
    grammarPrefixes = [],
    helpHtml = "",
    historyEntries = [],
    compact = false,
    onFilterChanged,
    onReturn,
    onDownArrow,
    onUpArrow,
    class: className = "",
  }: Props = $props();

  let helpOpen = $state(false);
  let historyOpen = $state(false);
  let historySelectedIdx = $state(0);
  let inputEl = $state<HTMLInputElement | null>(null);
  let debounceTimer: ReturnType<typeof setTimeout> | null = null;

  const grammarTokens = $derived.by(() => {
    if (!value || grammarPrefixes.length === 0) return [];
    const tokens: { text: string; isPrefix: boolean }[] = [];
    const regex = /(\S+|\s+)/g;
    let match: RegExpExecArray | null;
    while ((match = regex.exec(value)) !== null) {
      const chunk = match[0];
      const matchedPrefix = grammarPrefixes.find((p) =>
        chunk.toLowerCase().startsWith(p.toLowerCase()),
      );
      if (matchedPrefix) {
        tokens.push({ text: chunk.slice(0, matchedPrefix.length), isPrefix: true });
        if (chunk.length > matchedPrefix.length) {
          tokens.push({ text: chunk.slice(matchedPrefix.length), isPrefix: false });
        }
      } else {
        tokens.push({ text: chunk, isPrefix: false });
      }
    }
    return tokens;
  });

  const filteredHistory = $derived.by(() => {
    if (historyEntries.length === 0) return [];
    const q = value.trim().toLowerCase();
    const matched = q ? historyEntries.filter((e) => e.toLowerCase().includes(q)) : historyEntries;
    return matched.length > 0 ? matched : historyEntries;
  });

  const inlineSuffix = $derived.by(() => {
    if (!value) return "";
    if (grammarPrefixes.length > 0) {
      const parts = value.split(/\s+/);
      const tail = parts[parts.length - 1] ?? "";
      if (tail.length >= 2) {
        const candidate = grammarPrefixes.find(
          (p) => p.length > tail.length && p.toLowerCase().startsWith(tail.toLowerCase()),
        );
        if (candidate) return candidate.slice(tail.length);
      }
    }
    const histMatch = historyEntries.find((e) => e.length > value.length && e.startsWith(value));
    return histMatch ? histMatch.slice(value.length) : "";
  });

  function scheduleFilter(next: string) {
    if (debounceTimer) clearTimeout(debounceTimer);
    if (debounceMs <= 0) {
      onFilterChanged?.(next);
      return;
    }
    debounceTimer = setTimeout(() => {
      onFilterChanged?.(next);
    }, debounceMs);
  }

  function handleKeyDown(e: KeyboardEvent) {
    if (e.key === "Escape" && helpOpen) {
      e.preventDefault();
      helpOpen = false;
      return;
    }
    if (e.ctrlKey && e.code === "Space" && historyEntries.length > 0) {
      e.preventDefault();
      historyOpen = !historyOpen;
      historySelectedIdx = 0;
      return;
    }
    if ((e.key === "Tab" || e.key === "ArrowRight") && !e.shiftKey && inlineSuffix) {
      e.preventDefault();
      value += inlineSuffix;
      scheduleFilter(value);
      return;
    }
    if (historyOpen) {
      if (e.key === "Escape") {
        e.preventDefault();
        historyOpen = false;
        return;
      }
      if (e.key === "ArrowDown") {
        e.preventDefault();
        historySelectedIdx = (historySelectedIdx + 1) % Math.max(1, filteredHistory.length);
        return;
      }
      if (e.key === "ArrowUp") {
        e.preventDefault();
        const len = Math.max(1, filteredHistory.length);
        historySelectedIdx = (historySelectedIdx - 1 + len) % len;
        return;
      }
      if (e.key === "Enter" || e.key === "Tab") {
        const chosen = filteredHistory[historySelectedIdx];
        if (chosen) {
          e.preventDefault();
          value = chosen;
          historyOpen = false;
          scheduleFilter(value);
          return;
        }
      }
    }
    if (e.key === "Enter") {
      if (debounceTimer) {
        clearTimeout(debounceTimer);
        debounceTimer = null;
      }
      onFilterChanged?.(value);
      onReturn?.();
    } else if (e.key === "ArrowDown") {
      onDownArrow?.();
    } else if (e.key === "ArrowUp") {
      onUpArrow?.();
    }
  }

  onDestroy(() => {
    if (debounceTimer) clearTimeout(debounceTimer);
  });
</script>

<div class="cui-search-bar {className}" data-cui-component="SearchBar">
  <div class="cui-search-input-host">
    {#if grammarTokens.some((t) => t.isPrefix) || inlineSuffix}
      <div class="cui-search-overlay" data-compact={compact ? "true" : undefined} aria-hidden="true">
        {#each grammarTokens as tok}
          {#if tok.isPrefix}
            <span class="cui-search-pill">{tok.text}</span>
          {:else}
            <span class="cui-search-plain">{tok.text}</span>
          {/if}
        {/each}
        {#if !grammarTokens.length}
          <span class="cui-search-plain">{value}</span>
        {/if}
        {#if inlineSuffix}
          <span class="cui-search-ghost">{inlineSuffix}</span>
        {/if}
      </div>
    {/if}

    <TextInput
      bind:value
      bind:inputEl
      {placeholder}
      {compact}
      clearable={true}
      oninput={() => scheduleFilter(value)}
      onclear={() => scheduleFilter("")}
      onkeydown={handleKeyDown}
    />

    {#if helpHtml}
      <button
        type="button"
        class="cui-search-help-btn"
        title="Search syntax and examples"
        aria-label="Search syntax help"
        onclick={() => (helpOpen = !helpOpen)}
      >
        <HelpCircle size={14} />
      </button>
    {/if}
  </div>

  {#if helpOpen && helpHtml}
    <div class="cui-search-popover-anchor">
      <PopoverCard class="cui-search-help-card">
        <div class="cui-search-help-html cui-selectable">
          {@html helpHtml}
        </div>
        <div class="cui-hint">Select any example to copy it · Esc closes</div>
      </PopoverCard>
    </div>
  {/if}

  {#if historyOpen && filteredHistory.length > 0}
    <div class="cui-search-popover-anchor">
      <PopoverCard class="cui-history-popup">
        {#each filteredHistory as entry, idx (entry)}
          <button
            type="button"
            class="cui-history-row"
            data-active={idx === historySelectedIdx ? "true" : undefined}
            onclick={() => {
              value = entry;
              historyOpen = false;
              scheduleFilter(value);
              inputEl?.focus();
            }}
          >
            {entry}
          </button>
        {/each}
      </PopoverCard>
    </div>
  {/if}
</div>

<style>
  .cui-search-bar {
    position: relative;
    width: 100%;
  }

  .cui-search-input-host {
    position: relative;
    display: flex;
    align-items: center;
    gap: 4px;
  }

  .cui-search-overlay {
    position: absolute;
    inset: 0;
    display: flex;
    align-items: center;
    padding: var(--component-input-padding-vertical) var(--component-input-padding-horizontal);
    font-size: var(--semantic-font-size-base);
    white-space: pre;
    overflow: hidden;
    pointer-events: none;
    z-index: 2;
  }

  .cui-search-overlay[data-compact="true"] {
    padding-inline: var(--component-input-padding-horizontal-compact);
    font-size: var(--semantic-font-size-xs);
  }

  .cui-search-plain {
    color: transparent;
  }

  .cui-search-pill {
    color: transparent;
    background-color: var(--component-input-search-pill-fill);
    border-radius: var(--component-input-search-pill-radius);
    padding: 1px var(--component-input-search-pill-padding);
    margin: -1px calc(-1 * var(--component-input-search-pill-padding));
  }

  .cui-search-ghost {
    color: var(--semantic-color-text-dim);
  }

  .cui-search-help-btn {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    width: 24px;
    height: 24px;
    color: var(--semantic-color-text-secondary);
    flex-shrink: 0;
  }

  .cui-search-help-btn:hover {
    color: var(--semantic-color-accent-primary);
  }

  .cui-search-popover-anchor {
    position: absolute;
    top: calc(100% + 4px);
    left: 0;
    right: 0;
    z-index: 150;
  }

  :global(.cui-search-help-card) {
    padding: 12px 14px;
    display: flex;
    flex-direction: column;
    gap: 8px;
  }

  .cui-search-help-html {
    font-size: var(--semantic-font-size-sm);
    color: var(--semantic-color-text-primary);
  }

  :global(.cui-history-popup) {
    padding: 4px;
    display: flex;
    flex-direction: column;
    max-height: 220px;
    overflow-y: auto;
  }

  .cui-history-row {
    text-align: left;
    padding: 4px 8px;
    border-radius: var(--semantic-geometry-radius-xs);
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-xs);
  }

  .cui-history-row[data-active="true"],
  .cui-history-row:hover {
    background-color: var(--semantic-color-surface-selection);
  }
</style>
