<script lang="ts">
  import Button from "./Button.svelte";

  export interface SegmentItem {
    id: number;
    label: string;
    toggleColor?: string;
  }

  type Props = {
    items: SegmentItem[];
    selectedId?: number;
    compact?: boolean;
    exclusive?: boolean;
    onSelect?: (id: number) => void;
  };

  let {
    items,
    selectedId = $bindable(-1),
    compact = true,
    exclusive = true,
    onSelect,
  }: Props = $props();

  function segmentFor(index: number, total: number): "none" | "first" | "middle" | "last" {
    if (total <= 1) return "none";
    if (index === 0) return "first";
    if (index === total - 1) return "last";
    return "middle";
  }

  function select(id: number) {
    if (exclusive) {
      selectedId = id;
    } else {
      selectedId = selectedId === id ? -1 : id;
    }
    onSelect?.(selectedId);
  }
</script>

<div class="cui-button-group" data-cui-component="ButtonGroup" role="group">
  {#each items as item, idx (item.id)}
    <Button
      {compact}
      checked={selectedId === item.id}
      segment={segmentFor(idx, items.length)}
      segmentToggleColor={item.toggleColor}
      onclick={() => select(item.id)}
    >
      {item.label}
    </Button>
  {/each}
</div>

<style>
  .cui-button-group {
    display: inline-flex;
    align-items: center;
  }
</style>
