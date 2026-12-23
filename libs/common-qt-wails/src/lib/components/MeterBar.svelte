<script lang="ts">
  import { Progress } from "bits-ui";
  import { tokens } from "../tokens/tokens";
  import { lighter } from "../utilities/color";
  import { themeColor, themeStore, type ColorRole } from "../utilities/theme.svelte";

  type Props = {
    value?: number;
    min?: number;
    max?: number;
    caption?: string;
    fillRole?: ColorRole;
    fill?: string;
    highlight?: string;
    indeterminate?: boolean;
    vertical?: boolean;
    label?: string;
  };

  let {
    value = 0,
    min = 0,
    max = 1,
    caption = "",
    fillRole,
    fill,
    highlight,
    indeterminate = false,
    vertical = false,
    label = "Meter",
  }: Props = $props();

  let fraction = $derived.by(() => {
    const span = max - min;
    if (span <= 0) return 0;
    return Math.min(1, Math.max(0, (value - min) / span));
  });

  let resolvedFill = $derived.by(() => {
    void themeStore.config;
    if (fill) return fill;
    if (fillRole) return themeColor(fillRole);
    return tokens["component.meter.fill-color"];
  });

  let top = $derived(highlight ?? lighter(resolvedFill, 1.12));
</script>

<div class="cui-meter-wrap" data-cui-component="MeterBar" data-vertical={vertical ? "true" : "false"}>
  {#if caption}
    <div class="cui-meter__caption">{caption}</div>
  {/if}
  <Progress.Root
    value={indeterminate ? null : Math.round(fraction * 100)}
    max={100}
    class="cui-meter"
    data-vertical={vertical ? "true" : "false"}
    aria-label={caption || label}
  >
    <span
      class="cui-meter__chunk"
      data-indeterminate={indeterminate ? "true" : "false"}
      data-vertical={vertical ? "true" : "false"}
      style:width={vertical ? "100%" : indeterminate ? "30%" : `${fraction * 100}%`}
      style:height={vertical ? (indeterminate ? "30%" : `${fraction * 100}%`) : "100%"}
      style:--cui-meter-top={top}
      style:--cui-meter-bottom={resolvedFill}
    ></span>
  </Progress.Root>
</div>

<style>
  .cui-meter-wrap {
    display: flex;
    flex-direction: column;
    gap: var(--component-meter-caption-gap);
    width: 100%;
    min-width: 32px;
  }

  .cui-meter-wrap[data-vertical="true"] {
    width: 22px;
    height: var(--component-slider-vertical-length);
  }

  .cui-meter__caption {
    text-align: right;
    font-size: var(--semantic-font-size-xs);
    color: var(--semantic-color-text-secondary);
    padding-inline: 2px;
    white-space: nowrap;
    overflow: hidden;
    text-overflow: ellipsis;
  }

  :global(.cui-meter) {
    position: relative;
    display: block;
    width: 100%;
    height: var(--component-meter-height);
    border-radius: calc(var(--component-meter-height) / 2);
    background: var(--component-meter-track-color);
    overflow: hidden;
  }

  :global(.cui-meter[data-vertical="true"]) {
    height: 100%;
    display: flex;
    align-items: flex-end;
  }

  .cui-meter__chunk {
    display: block;
    height: 100%;
    border-radius: calc(var(--component-meter-height) / 2);
    background: linear-gradient(180deg, var(--cui-meter-top) 0%, var(--cui-meter-bottom) 100%);
    transition: width var(--primitive-motion-duration-hover)
      var(--primitive-motion-easing-out-cubic);
  }

  .cui-meter__chunk[data-indeterminate="true"] {
    position: absolute;
    left: 0;
    will-change: transform;
    animation: cui-meter-slide var(--primitive-motion-duration-indeterminate-slide)
      var(--primitive-motion-easing-in-out-sine) infinite alternate;
  }

  @keyframes cui-meter-slide {
    from {
      transform: translateX(0%);
    }
    to {
      transform: translateX(233.333%);
    }
  }
</style>
