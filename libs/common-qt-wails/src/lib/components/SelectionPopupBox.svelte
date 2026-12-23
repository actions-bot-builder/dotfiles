<script lang="ts">
  import { Check } from "@lucide/svelte";
  import PopoverCard from "./PopoverCard.svelte";
  import TextInput from "./TextInput.svelte";
  import Button from "./Button.svelte";
  import { currentTagStyle, themeColor, themeStore } from "../utilities/theme.svelte";
  import { tintedSurface, toCssRgba } from "../utilities/color";

  type Props = {
    items: string[];
    selected?: string[];
    singleSelection?: boolean;
    title?: string;
    searchPlaceholder?: string;
    showClearOption?: boolean;
    clearOptionLabel?: string;
    sentinelItemCount?: number;
    useTagColors?: boolean;
    onSelectionChanged?: (selected: string[]) => void;
    onClose?: () => void;
    class?: string;
  };

  let {
    items,
    selected = $bindable([]),
    singleSelection = false,
    title = "Select:",
    searchPlaceholder = "Filter...",
    showClearOption = false,
    clearOptionLabel = "All",
    sentinelItemCount = 0,
    useTagColors = false,
    onSelectionChanged,
    onClose,
    class: className = "",
  }: Props = $props();

  let query = $state("");

  const orderedItems = $derived.by(() => {
    if (sentinelItemCount > 0) return items;
    const sel: string[] = [];
    const rest: string[] = [];
    for (const item of items) {
      if (selected.some((s) => s.toLowerCase() === item.toLowerCase())) {
        sel.push(item);
      } else {
        rest.push(item);
      }
    }
    return [...sel, ...rest];
  });

  const visibleItems = $derived.by(() => {
    const q = query.trim().toLowerCase();
    if (!q) return orderedItems;
    return orderedItems.filter((item) => item.toLowerCase().includes(q));
  });

  function isSelected(item: string): boolean {
    return selected.some((s) => s.toLowerCase() === item.toLowerCase());
  }

  function toggleItem(item: string) {
    if (singleSelection) {
      selected = isSelected(item) ? [] : [item];
      onSelectionChanged?.(selected);
      onClose?.();
      return;
    }
    if (isSelected(item)) {
      selected = selected.filter((s) => s.toLowerCase() !== item.toLowerCase());
    } else {
      selected = [...selected, item];
    }
    onSelectionChanged?.(selected);
  }

  function rowStyle(item: string, isSel: boolean) {
    void themeStore.config;
    if (!useTagColors) {
      return {
        fill: isSel ? themeColor("Selection") : toCssRgba(themeColor("Surface"), 150),
        ink: themeColor("PrimaryText"),
      };
    }
    const style = currentTagStyle(item);
    return {
      fill: isSel ? style.bg : toCssRgba(style.bg, 150),
      ink: style.text,
    };
  }
</script>

<PopoverCard class="cui-sel-popup {className}">
  {#if title}
    <div class="cui-section-title cui-sel-title">{title}</div>
  {/if}
  <TextInput
    bind:value={query}
    compact={true}
    placeholder={searchPlaceholder}
    onReturn={() => {
      const first = visibleItems[0];
      if (first) toggleItem(first);
    }}
  />
  <div class="cui-sel-list">
    {#if showClearOption}
      {@const allSel = selected.length === 0}
      <Button
        compact={true}
        textAlign="left"
        instanceFill={allSel
          ? tintedSurface(themeColor("Success"), 0.16, themeColor("WindowBackground"))
          : toCssRgba(themeColor("Surface"), 150)}
        instanceBorder="transparent"
        instanceInk={allSel ? themeColor("SuccessText") : themeColor("SecondaryText")}
        onclick={() => {
          selected = [];
          onSelectionChanged?.([]);
          onClose?.();
        }}
      >
        {#if allSel}<Check size={12} />{/if}
        <span>{clearOptionLabel}</span>
      </Button>
      <div class="cui-sel-divider"></div>
    {/if}

    {#each visibleItems as item, idx (item)}
      {@const sel = isSelected(item)}
      {@const colors = rowStyle(item, sel)}
      <Button
        compact={true}
        textAlign="left"
        instanceFill={colors.fill}
        instanceBorder="transparent"
        instanceInk={colors.ink}
        onclick={() => toggleItem(item)}
      >
        {#if sel}<Check size={12} />{/if}
        <span>{item}</span>
      </Button>
      {#if idx < sentinelItemCount && idx + 1 < visibleItems.length}
        <div class="cui-sel-divider"></div>
      {/if}
    {/each}
    {#if visibleItems.length === 0}
      <div class="cui-caption">No options available.</div>
    {/if}
  </div>
</PopoverCard>

<style>
  :global(.cui-sel-popup) {
    width: 196px;
    max-height: 320px;
    padding: 8px;
    display: flex;
    flex-direction: column;
    gap: 6px;
  }

  .cui-sel-title {
    padding-inline: 2px;
  }

  .cui-sel-list {
    display: flex;
    flex-direction: column;
    gap: 4px;
    overflow-y: auto;
    max-height: 220px;
  }

  .cui-sel-divider {
    height: 1px;
    width: 100%;
  }
</style>
