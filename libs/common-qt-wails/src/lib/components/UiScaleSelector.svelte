<script lang="ts">
  import NumberInput from "./NumberInput.svelte";

  type Props = {
    percent?: number;
    onchange?: (percent: number) => void;
  };

  let { percent = $bindable(100), onchange }: Props = $props();

  $effect(() => {
    onchange?.(percent);
  });
</script>

<div class="cui-ui-scale" data-cui-component="UiScaleSelector">
  <NumberInput bind:value={percent} min={75} max={300} step={1} suffix="%" />
</div>

<style>
  .cui-ui-scale {
    width: 100%;
  }
</style>
