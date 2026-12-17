<script lang="ts">
  import PopoverCard from "./PopoverCard.svelte";
  import Slider from "./Slider.svelte";

  type Props = {
    value?: number;
    min?: number;
    max?: number;
    signedValue?: boolean;
    onValueChanged?: (value: number) => void;
    class?: string;
  };

  let {
    value = $bindable(0),
    min = 0,
    max = 100,
    signedValue = false,
    onValueChanged,
    class: className = "",
  }: Props = $props();

  const labelText = $derived(signedValue && value > 0 ? `+${value}%` : `${value}%`);
</script>

<PopoverCard class="cui-effect-popover {className}">
  <Slider bind:value {min} {max} step={1} onValueChange={(next) => onValueChanged?.(next)} />
  <span class="cui-effect-label">{labelText}</span>
</PopoverCard>

<style>
  :global(.cui-effect-popover) {
    display: flex;
    align-items: center;
    gap: 8px;
    width: 190px;
    height: 46px;
    padding: 8px 10px;
  }

  .cui-effect-label {
    width: 40px;
    text-align: right;
    font-size: var(--semantic-font-size-xs);
    font-weight: var(--primitive-font-weight-bold);
    color: var(--semantic-color-text-primary);
    flex-shrink: 0;
  }
</style>
