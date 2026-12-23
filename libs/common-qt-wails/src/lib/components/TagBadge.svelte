<script lang="ts">
  import { X } from "@lucide/svelte";
  import { currentTagStyle, themeStore } from "../utilities/theme.svelte";

  type Props = {
    tag: string;
    removable?: boolean;
    onRemove?: (tag: string) => void;
    class?: string;
  };

  let { tag, removable = false, onRemove, class: className = "" }: Props = $props();

  const style = $derived.by(() => {
    void themeStore.config;
    return currentTagStyle(tag);
  });
</script>

<span
  class="cui-tag-badge {className}"
  data-cui-component="TagBadge"
  style:background-color={style.bg}
  style:color={style.text}
>
  <span class="cui-tag-label">{tag}</span>
  {#if removable}
    <button
      type="button"
      class="cui-tag-remove"
      aria-label="Remove tag {tag}"
      style:color={style.text}
      onclick={() => onRemove?.(tag)}
    >
      <X size={10} strokeWidth={2.4} />
    </button>
  {/if}
</span>

<style>
  .cui-tag-badge {
    display: inline-flex;
    align-items: center;
    gap: 2px;
    height: var(--component-button-height-compact);
    padding-inline: 7px 3px;
    border-radius: var(--component-badge-tag-radius);
    font-size: var(--semantic-font-size-xs);
    font-weight: var(--primitive-font-weight-bold);
    box-shadow:
      inset 0 2px 4px rgba(0, 0, 0, 0.14),
      inset 0 -2px 5px rgba(0, 0, 0, 0.18);
  }

  .cui-tag-badge:not(:has(.cui-tag-remove)) {
    padding-inline: var(--component-badge-tag-padding-x);
  }

  .cui-tag-remove {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    width: 18px;
    height: 18px;
    border: none;
    padding: 0;
    background: transparent;
    cursor: pointer;
    opacity: 0.85;
  }

  .cui-tag-remove:hover {
    opacity: 1;
  }
</style>
