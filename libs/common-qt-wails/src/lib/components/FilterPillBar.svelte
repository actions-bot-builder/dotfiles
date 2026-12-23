<script lang="ts">
  import Button from "./Button.svelte";

  export interface FilterPillItem {
    id: number;
    label: string;
    badge?: number;
    tooltip?: string;
    visible?: boolean;
  }

  type Props = {
    items: FilterPillItem[];
    selectedId?: number;
    exclusive?: boolean;
    onSelectionChanged?: (id: number) => void;
    class?: string;
  };

  let {
    items,
    selectedId = $bindable(0),
    exclusive = true,
    onSelectionChanged,
    class: className = "",
  }: Props = $props();

  function select(id: number) {
    if (exclusive) {
      selectedId = id;
    } else {
      selectedId = selectedId === id ? -1 : id;
    }
    onSelectionChanged?.(selectedId);
  }
</script>

<div class="cui-pill-bar {className}" data-cui-component="FilterPillBar">
  {#each items as item (item.id)}
    {#if item.visible !== false}
      <Button
        variant="pill"
        compact={true}
        checked={selectedId === item.id}
        title={item.tooltip}
        onclick={() => select(item.id)}
      >
        {item.badge !== undefined && item.badge >= 0 ? `${item.label} (${item.badge})` : item.label}
      </Button>
    {/if}
  {/each}
</div>

<style>
  .cui-pill-bar {
    display: flex;
    align-items: center;
    flex-wrap: wrap;
    gap: 6px;
  }
</style>
