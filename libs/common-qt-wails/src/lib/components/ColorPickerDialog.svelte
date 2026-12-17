<script lang="ts">
  import { untrack } from "svelte";
  import Dialog from "./Dialog.svelte";
  import Button from "./Button.svelte";
  import TextInput from "./TextInput.svelte";
  import NumberInput from "./NumberInput.svelte";
  import Slider from "./Slider.svelte";
  import { hsvToRgb, parseColor, rgbToHsv, toHexString } from "../utilities/color";

  type Props = {
    open?: boolean;
    title?: string;
    initialColor?: string;
    showAlpha?: boolean;
    onPick?: (hex: string) => void;
  };

  let {
    open = $bindable(false),
    title = "Pick colour",
    initialColor = "#ffffff",
    showAlpha = false,
    onPick,
  }: Props = $props();

  let hue = $state(0);
  let sat = $state(0);
  let val = $state(100);
  let alpha = $state(255);
  let hexInput = $state("#FFFFFF");
  let exactHex = $state<string | null>(null);

  const customPalette = [
    "#94b4ea", "#9cc488", "#f0d8a0", "#e08086",
    "#b4a8e0", "#a8d4e0", "#f8b888", "#e0a4b8",
    "#3a4f7a", "#262f3e", "#1c212b", "#e4dfc8",
  ];

  function currentHexFromHsv(): string {
    const rgb = hsvToRgb(hue, sat / 100, val / 100);
    return toHexString({ ...rgb, a: (showAlpha ? alpha : 255) / 255 });
  }

  $effect(() => {
    const isOpen = open;
    const seed = initialColor || "#ffffff";
    if (!isOpen) return;
    // Untrack HSV state writes so moving sliders or clicking swatches does not
    // re-trigger this initial-seed effect and revert the picked colour.
    untrack(() => {
      try {
        const c = parseColor(seed);
        const hsv = rgbToHsv(c.r, c.g, c.b);
        hue = Math.round(hsv.h);
        sat = Math.round(hsv.s * 100);
        val = Math.round(hsv.v * 100);
        alpha = showAlpha ? Math.round(c.a * 255) : 255;
        exactHex = toHexString({ ...c, a: showAlpha ? c.a : 1 });
        hexInput = exactHex;
      } catch {
        hue = 0;
        sat = 0;
        val = 100;
        alpha = 255;
        exactHex = null;
        hexInput = "#FFFFFF";
      }
    });
  });

  let previewColor = $derived.by(() => {
    if (exactHex) return exactHex;
    const rgb = hsvToRgb(hue, sat / 100, val / 100);
    return toHexString({ ...rgb, a: (showAlpha ? alpha : 255) / 255 });
  });

  function syncFromHsv() {
    exactHex = null;
    hexInput = currentHexFromHsv();
  }

  function applyHexText(text: string) {
    hexInput = text;
    try {
      const c = parseColor(text);
      const hsv = rgbToHsv(c.r, c.g, c.b);
      hue = Math.round(hsv.h);
      sat = Math.round(hsv.s * 100);
      val = Math.round(hsv.v * 100);
      if (showAlpha) alpha = Math.round(c.a * 255);
      exactHex = toHexString({ ...c, a: showAlpha ? c.a : 1 });
    } catch {
      // keep user typing
    }
  }
</script>

<Dialog bind:open {title}>
  <div class="cui-picker-grid">
    <div class="cui-picker-preview" style:background-color={previewColor}></div>
    <div class="cui-picker-controls">
      <div class="cui-picker-row">
        <span class="cui-caption">Hue</span>
        <Slider bind:value={hue} min={0} max={359} step={1} onValueChange={syncFromHsv} />
        <NumberInput bind:value={hue} min={0} max={359} compact={true} />
      </div>
      <div class="cui-picker-row">
        <span class="cui-caption">Sat</span>
        <Slider bind:value={sat} min={0} max={100} step={1} onValueChange={syncFromHsv} />
        <NumberInput bind:value={sat} min={0} max={100} suffix="%" compact={true} />
      </div>
      <div class="cui-picker-row">
        <span class="cui-caption">Val</span>
        <Slider bind:value={val} min={0} max={100} step={1} onValueChange={syncFromHsv} />
        <NumberInput bind:value={val} min={0} max={100} suffix="%" compact={true} />
      </div>
      {#if showAlpha}
        <div class="cui-picker-row">
          <span class="cui-caption">Alpha</span>
          <Slider bind:value={alpha} min={0} max={255} step={1} onValueChange={syncFromHsv} />
          <NumberInput bind:value={alpha} min={0} max={255} compact={true} />
        </div>
      {/if}
      <div class="cui-picker-row">
        <span class="cui-caption">Hex</span>
        <TextInput
          value={hexInput}
          compact={true}
          class="cui-picker-hex"
          oninput={(e) => applyHexText(e.currentTarget.value)}
        />
      </div>
    </div>
  </div>

  <div class="cui-picker-wells">
    {#each customPalette as swatch (swatch)}
      <button
        type="button"
        class="cui-picker-well"
        style:background-color={swatch}
        title={swatch}
        aria-label="Select colour {swatch}"
        onclick={() => applyHexText(swatch)}
      ></button>
    {/each}
  </div>

  {#snippet footer()}
    <Button onclick={() => (open = false)}>Cancel</Button>
    <Button
      variant="success"
      onclick={() => {
        onPick?.(previewColor);
        open = false;
      }}
    >
      OK
    </Button>
  {/snippet}
</Dialog>

<style>
  .cui-picker-grid {
    display: flex;
    gap: 12px;
    align-items: stretch;
  }

  .cui-picker-preview {
    width: 72px;
    border-radius: var(--semantic-geometry-radius-base);
    border: 1px solid var(--semantic-color-border-default);
    flex-shrink: 0;
  }

  .cui-picker-controls {
    flex: 1;
    display: flex;
    flex-direction: column;
    gap: 6px;
  }

  .cui-picker-row {
    display: grid;
    grid-template-columns: 38px 1fr 76px;
    align-items: center;
    gap: 8px;
  }

  /* The hex row has no number column, so let the field span it. */
  :global(.cui-picker-hex) {
    grid-column: 2 / 4;
    width: 100%;
  }

  .cui-picker-wells {
    display: grid;
    grid-template-columns: repeat(6, 1fr);
    gap: 6px;
  }

  .cui-picker-well {
    height: 22px;
    border-radius: var(--primitive-radius-xs);
    border: 1px solid var(--semantic-color-border-artwork);
  }
</style>
