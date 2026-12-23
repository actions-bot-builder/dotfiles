<script lang="ts">
  type Props = {
    durationMs?: number;
    positionMs?: number;
    loopAMs?: number;
    loopBMs?: number;
    peaks?: number[];
    onSeek?: (positionMs: number) => void;
    class?: string;
  };

  let {
    durationMs = 240000,
    positionMs = $bindable(120000),
    loopAMs = 30000,
    loopBMs = 90000,
    peaks,
    onSeek,
    class: className = "",
  }: Props = $props();

  const barCount = 85;
  const resolvedPeaks = $derived(
    peaks ??
      Array.from({ length: barCount }, (_, i) => {
        const wave = 0.28 + 0.55 * Math.abs(Math.sin(i * 0.27) * Math.cos(i * 0.11));
        return Math.min(1, Math.max(0.08, wave));
      }),
  );

  const playFraction = $derived(durationMs > 0 ? Math.max(0, Math.min(1, positionMs / durationMs)) : 0);
  const aFrac = $derived(durationMs > 0 && loopAMs >= 0 ? Math.max(0, Math.min(1, loopAMs / durationMs)) : -1);
  const bFrac = $derived(durationMs > 0 && loopBMs >= 0 ? Math.max(0, Math.min(1, loopBMs / durationMs)) : -1);

  function seekFromEvent(e: MouseEvent) {
    const rect = (e.currentTarget as HTMLElement).getBoundingClientRect();
    const frac = Math.max(0, Math.min(1, (e.clientX - rect.left) / rect.width));
    positionMs = Math.round(frac * durationMs);
    onSeek?.(positionMs);
  }
</script>

<!-- svelte-ignore a11y_no_noninteractive_tabindex -->
<div
  class="cui-panel cui-waveform {className}"
  data-cui-component="WaveformBar"
  role="slider"
  tabindex={0}
  aria-label="Waveform seek bar"
  aria-valuemin={0}
  aria-valuemax={durationMs}
  aria-valuenow={positionMs}
  onclick={seekFromEvent}
  onkeydown={(e) => {
    if (e.key === "ArrowRight") {
      e.preventDefault();
      positionMs = Math.min(durationMs, positionMs + 5000);
      onSeek?.(positionMs);
    } else if (e.key === "ArrowLeft") {
      e.preventDefault();
      positionMs = Math.max(0, positionMs - 5000);
      onSeek?.(positionMs);
    }
  }}
>
  {#if aFrac >= 0 && bFrac > aFrac}
    <div
      class="cui-waveform-loop-band"
      style:left="{aFrac * 100}%"
      style:width="{(bFrac - aFrac) * 100}%"
    ></div>
  {/if}

  <div class="cui-waveform-bars">
    {#each resolvedPeaks as peak, i (i)}
      {@const played = i / resolvedPeaks.length <= playFraction}
      <span
        class="cui-waveform-bar"
        data-played={played ? "true" : "false"}
        style:height="{Math.round(peak * 76)}%"
      ></span>
    {/each}
  </div>

  {#if aFrac >= 0}
    <div class="cui-waveform-marker" style:left="{aFrac * 100}%"><span>A</span></div>
  {/if}
  {#if bFrac >= 0}
    <div class="cui-waveform-marker" style:left="{bFrac * 100}%"><span>B</span></div>
  {/if}
  <div class="cui-waveform-playhead" style:left="{playFraction * 100}%"></div>
</div>

<style>
  .cui-waveform {
    position: relative;
    width: 100%;
    height: 76px;
    border-radius: var(--primitive-radius-xs);
    cursor: pointer;
    overflow: hidden;
    user-select: none;
  }

  .cui-waveform-loop-band {
    position: absolute;
    top: 0;
    bottom: 0;
    background: var(--semantic-color-accent-primary);
    opacity: 0.25;
    pointer-events: none;
  }

  .cui-waveform-bars {
    position: absolute;
    inset: 0;
    display: flex;
    align-items: center;
    gap: 1px;
    padding-inline: 2px;
  }

  .cui-waveform-bar {
    flex: 1;
    min-height: 4px;
    border-radius: 1px;
    background: var(--semantic-color-surface-selection);
  }

  .cui-waveform-bar[data-played="true"] {
    background: var(--semantic-color-accent-primary);
  }

  .cui-waveform-marker {
    position: absolute;
    top: 0;
    bottom: 0;
    width: 2px;
    background: var(--semantic-color-accent-primary);
    pointer-events: none;
  }

  .cui-waveform-marker span {
    position: absolute;
    top: 2px;
    left: 3px;
    font-size: 10px;
    font-weight: var(--primitive-font-weight-bold);
    color: var(--semantic-color-accent-primary);
  }

  .cui-waveform-playhead {
    position: absolute;
    top: 2px;
    bottom: 2px;
    width: 2px;
    background: var(--semantic-color-text-primary);
    pointer-events: none;
  }
</style>
