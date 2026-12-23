<script lang="ts">
  import { ChevronDown, ChevronUp, X } from "@lucide/svelte";
  import TextInput from "./TextInput.svelte";
  import PopoverCard from "./PopoverCard.svelte";

  type Props = {
    open?: boolean;
    query?: string;
    matchCount?: number;
    currentMatch?: number;
    onSearch?: (query: string) => void;
    onNext?: () => void;
    onPrev?: () => void;
    onClose?: () => void;
    class?: string;
  };

  let {
    open = $bindable(false),
    query = $bindable(""),
    matchCount = 0,
    currentMatch = -1,
    onSearch,
    onNext,
    onPrev,
    onClose,
    class: className = "",
  }: Props = $props();

  let inputEl = $state<HTMLInputElement | null>(null);

  $effect(() => {
    if (open) {
      queueMicrotask(() => {
        inputEl?.focus();
        inputEl?.select();
      });
    }
  });

  const counterText = $derived.by(() => {
    if (!query) return "";
    if (matchCount === 0) return "No results";
    return `${currentMatch + 1}/${matchCount}`;
  });
</script>

{#if open}
  <PopoverCard class="cui-find-bar {className}" borderColor="var(--semantic-color-border-default)">
    <div class="cui-find-input-wrap">
      <TextInput
        bind:value={query}
        bind:inputEl
        compact={true}
        clearable={true}
        clearOnEscape={false}
        placeholder="Find"
        oninput={() => onSearch?.(query)}
        onclear={() => onSearch?.("")}
        onkeydown={(e) => {
          if (e.key === "Escape") {
            e.preventDefault();
            open = false;
            onClose?.();
          } else if (e.key === "Enter") {
            e.preventDefault();
            if (e.shiftKey) onPrev?.();
            else onNext?.();
          }
        }}
      />
    </div>
    <span class="cui-find-counter">{counterText}</span>
    <button
      type="button"
      class="cui-find-btn"
      title="Previous match"
      aria-label="Previous match"
      onclick={() => onPrev?.()}
    >
      <ChevronUp size={13} />
    </button>
    <button
      type="button"
      class="cui-find-btn"
      title="Next match"
      aria-label="Next match"
      onclick={() => onNext?.()}
    >
      <ChevronDown size={13} />
    </button>
    <button
      type="button"
      class="cui-find-btn"
      title="Close"
      aria-label="Close"
      onclick={() => {
        open = false;
        onClose?.();
      }}
    >
      <X size={13} />
    </button>
  </PopoverCard>
{/if}

<style>
  :global(.cui-find-bar) {
    display: inline-flex;
    align-items: center;
    gap: 4px;
    padding: 4px 4px 4px 6px;
    background: var(--semantic-color-surface-elevated);
  }

  .cui-find-input-wrap {
    width: 170px;
  }

  .cui-find-counter {
    min-width: 52px;
    text-align: center;
    font-size: var(--semantic-font-size-2xs);
    color: var(--semantic-color-text-secondary);
  }

  .cui-find-btn {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    width: 22px;
    height: 22px;
    border-radius: var(--primitive-radius-xs);
    color: var(--semantic-color-text-primary);
  }

  .cui-find-btn:hover {
    background: var(--semantic-color-surface-selection);
  }
</style>
