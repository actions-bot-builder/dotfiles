<script lang="ts">
  import { Slider } from "bits-ui";

  type Props = {
    value?: number;
    min?: number;
    max?: number;
    step?: number;
    disabled?: boolean;
    vertical?: boolean;
    label?: string;
    onValueChange?: (value: number) => void;
  };

  let {
    value = $bindable(0.45),
    min = 0,
    max = 1,
    step = 0.01,
    disabled = false,
    vertical = false,
    label = "Slider",
    onValueChange,
  }: Props = $props();

  function commit(next: number[]) {
    const raw = next[0] ?? min;
    if (raw === value) return;
    value = raw;
    onValueChange?.(value);
  }
</script>

<!-- The multi-thumb API with one thumb: it is the stable contract Bits exposes
     for a single-value slider, and it keeps the value type explicit. -->
<Slider.Root
  type="multiple"
  value={[value]}
  {min}
  {max}
  {step}
  {disabled}
  orientation={vertical ? "vertical" : "horizontal"}
  class="cui-slider"
  data-vertical={vertical}
  onValueChange={commit}
>
  <Slider.Range class="cui-slider__range" />
  <Slider.Thumb index={0} class="cui-slider__thumb" aria-label={label} />
</Slider.Root>

<style>
  /* CC_Slider: a 4px rail inset by the handle's radius at both ends, the accent
     fill running to the handle's centre, and a 12px disc ringed in the panel
     surface. A QSlider is Expanding along its axis, so the horizontal control
     fills its row and the vertical one keeps the fixed vertical length. */
  :global(.cui-slider) {
    position: relative;
    display: flex;
    align-items: center;
    /* Expanding: fill a block parent, and take only the free space of a flex
       row so a label beside it keeps its own width. */
    flex: 1 1 0%;
    width: 100%;
    height: var(--semantic-geometry-control-height-px);
    touch-action: none;
    user-select: none;
  }

  /* The vertical control is only as wide as its handle; the rail and the thumb
     share that centre line. */
  :global(.cui-slider[data-vertical="true"]) {
    flex: 0 0 auto;
    justify-content: center;
    width: calc(var(--component-slider-handle-radius) * 2);
    height: var(--component-slider-vertical-length);
  }

  :global(.cui-slider[data-disabled]) {
    opacity: 0.6;
  }

  /* The rail. Bits positions the range inside the root, so the track is painted
     by the root itself and only stops at the handle's radius. */
  :global(.cui-slider)::before {
    content: "";
    position: absolute;
    left: var(--component-slider-handle-radius);
    right: var(--component-slider-handle-radius);
    top: 50%;
    height: var(--component-slider-groove-thickness);
    margin-top: calc(var(--component-slider-groove-thickness) / -2);
    border-radius: calc(var(--component-slider-groove-thickness) / 2);
    background: var(--semantic-color-border-subtle);
  }

  :global(.cui-slider[data-vertical="true"])::before {
    top: var(--component-slider-handle-radius);
    bottom: var(--component-slider-handle-radius);
    left: 50%;
    right: auto;
    width: var(--component-slider-groove-thickness);
    height: auto;
    margin-top: 0;
    margin-left: calc(var(--component-slider-groove-thickness) / -2);
  }

  /* Bits positions the range left/right (top/bottom when vertical) but leaves
     its thickness to the consumer; without this it has no height and the fill
     never paints. */
  :global(.cui-slider__range) {
    position: absolute;
    top: 50%;
    height: var(--component-slider-groove-thickness);
    margin-top: calc(var(--component-slider-groove-thickness) / -2);
    background: var(--semantic-color-accent-primary);
    border-radius: calc(var(--component-slider-groove-thickness) / 2);
  }

  /* Bits starts the range at the container's edge, while the rail starts at the
     handle's radius; the margin moves the fill onto the rail. */
  :global(.cui-slider:not([data-vertical="true"]) .cui-slider__range) {
    margin-left: var(--component-slider-handle-radius);
  }

  /* Vertical: the inline styles own top/bottom, so the range only needs the
     horizontal thickness, centring and the same rail inset at the bottom. */
  :global(.cui-slider[data-vertical="true"] .cui-slider__range) {
    right: auto;
    left: 50%;
    width: var(--component-slider-groove-thickness);
    height: auto;
    margin-top: 0;
    margin-bottom: var(--component-slider-handle-radius);
    margin-left: calc(var(--component-slider-groove-thickness) / -2);
  }

  :global(.cui-slider__thumb) {
    display: block;
    width: calc(var(--component-slider-handle-radius) * 2);
    height: calc(var(--component-slider-handle-radius) * 2);
    border: var(--component-slider-handle-border-width) solid
      var(--semantic-color-surface-window);
    border-radius: 50%;
    background: var(--semantic-color-accent-primary);
    cursor: grab;
  }

  :global(.cui-slider__thumb:active) {
    cursor: grabbing;
  }

  :global(.cui-slider__thumb:focus-visible) {
    outline-offset: var(--primitive-spacing-2);
  }
</style>
