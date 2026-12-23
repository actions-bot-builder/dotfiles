<script lang="ts">
  import { Download } from "@lucide/svelte";
  import SmallButton from "./SmallButton.svelte";
  import BadgeButton from "./BadgeButton.svelte";
  import ComboBox from "./ComboBox.svelte";
  import Slider from "./Slider.svelte";
  import EffectSliderPopover from "./EffectSliderPopover.svelte";
  import { themeColor, themeStore } from "../utilities/theme.svelte";

  const BANDS = ["60", "170", "310", "600", "1k", "3k", "6k", "12k", "14k", "16k"];

  const BUILTIN_PRESETS: Record<string, number[]> = {
    Default: [0, 0, 0, 0, 0, 0, 0, 0, 0, 0],
    Classic: [0, 0, 0, 0, 0, 0, -2, -2, -2, -4],
    Dance: [5, 7, 6, 0, 0, -5, -5, 0, 5, 5],
    Club: [0, 0, 8, 5, 5, 5, 3, 0, 0, 0],
    "Full bass": [10, 10, 10, 6, 4, 0, -2, -4, -6, -8],
    Rock: [6, 5, 3, -1, -2, 2, 5, 6, 6, 6],
    Soft: [2, 1, 0, -1, 0, 2, 4, 5, 5, 5],
  };

  export interface AudioEffects {
    gains: number[];
    preampDb: number;
    tempoPercent: number;
    pitchPercent: number;
  }

  type Props = {
    effects?: AudioEffects;
    showTempo?: boolean;
    showPitch?: boolean;
    showDownload?: boolean;
    onEffectsChanged?: (effects: AudioEffects) => void;
    onDownloadRequested?: () => void;
    class?: string;
  };

  let {
    effects = $bindable({
      gains: Array(10).fill(0),
      preampDb: 0,
      tempoPercent: 100,
      pitchPercent: 0,
    }),
    showTempo = true,
    showPitch = true,
    showDownload = true,
    onEffectsChanged,
    onDownloadRequested,
    class: className = "",
  }: Props = $props();

  let selectedPreset = $state("Default");
  let tempoOpen = $state(false);
  let pitchOpen = $state(false);
  let svgEl = $state<SVGSVGElement | null>(null);
  let hoverBand = $state(-1);
  let activeBand = $state(-1);
  let dragging = $state(false);
  let lastY = 0;

  const W = 380;
  const H = 150;
  const PAD_L = 28;
  const PAD_R = 10;
  const PAD_T = 20;
  const PAD_B = 22;
  const GW = W - PAD_L - PAD_R;
  const GH = H - PAD_T - PAD_B;

  function bandX(idx: number): number {
    return PAD_L + ((idx + 0.5) / BANDS.length) * GW;
  }

  function gainY(db: number): number {
    const clamped = Math.max(-12, Math.min(12, db));
    return PAD_T + ((12 - clamped) / 24) * GH;
  }

  const points = $derived(
    BANDS.map((_, i) => ({ x: bandX(i), y: gainY(effects.gains[i] ?? 0) })),
  );

  // Monotone cubic Hermite curve matching EqualizerCurveWidget::paintEvent
  const curvePaths = $derived.by(() => {
    const pts = points;
    const n = pts.length;
    if (n === 0) return { line: "", fill: "" };
    const diffs: number[] = [];
    for (let i = 0; i < n - 1; i++) {
      diffs.push((pts[i + 1]?.y ?? 0) - (pts[i]?.y ?? 0));
    }
    const slopes = Array(n).fill(0) as number[];
    slopes[0] = diffs[0] ?? 0;
    slopes[n - 1] = diffs[n - 2] ?? 0;
    for (let i = 1; i < n - 1; i++) {
      const a = diffs[i - 1] ?? 0;
      const b = diffs[i] ?? 0;
      if (a * b > 0) slopes[i] = (2 * a * b) / (a + b);
    }

    let d = `M ${PAD_L} ${pts[0]!.y} L ${pts[0]!.x} ${pts[0]!.y}`;
    for (let i = 0; i < n - 1; i++) {
      const p0 = pts[i]!;
      const p1 = pts[i + 1]!;
      const dx = p1.x - p0.x;
      d += ` C ${p0.x + dx / 3} ${p0.y + (slopes[i] ?? 0) / 3}, ${p1.x - dx / 3} ${p1.y - (slopes[i + 1] ?? 0) / 3}, ${p1.x} ${p1.y}`;
    }
    d += ` L ${PAD_L + GW} ${pts[n - 1]!.y}`;
    const zeroY = gainY(0);
    const fill = `${d} L ${PAD_L + GW} ${zeroY} L ${PAD_L} ${zeroY} Z`;
    return { line: d, fill };
  });

  function graphPoint(clientX: number, clientY: number) {
    const rect = svgEl!.getBoundingClientRect();
    return {
      x: ((clientX - rect.left) / rect.width) * W,
      y: ((clientY - rect.top) / rect.height) * H,
    };
  }

  function bandAt(x: number): number {
    return Math.max(0, Math.min(BANDS.length - 1, Math.floor(((x - PAD_L) / GW) * BANDS.length)));
  }

  function gainAt(y: number): number {
    const frac = Math.max(0, Math.min(1, (y - PAD_T) / GH));
    return Math.round(12 - frac * 24);
  }

  function commitGains(nextGains: number[]) {
    effects = { ...effects, gains: nextGains };
    selectedPreset = "";
    onEffectsChanged?.(effects);
  }

  // A drag paints every band it sweeps, not only the one under the pointer, so
  // a fast move across the graph sets the whole span the way the Qt widget's
  // mouseMoveEvent does.
  function applyPointer(clientX: number, clientY: number) {
    if (!svgEl) return;
    const point = graphPoint(clientX, clientY);
    const band = bandAt(point.x);
    const from = activeBand >= 0 ? activeBand : band;
    const fromY = activeBand >= 0 ? lastY : point.y;
    const step = band >= from ? 1 : -1;
    const nextGains = [...effects.gains];
    let changed = false;
    for (let b = from; b !== band + step; b += step) {
      const t = band === from ? 1 : (b - from) / (band - from);
      const value = gainAt(fromY + t * (point.y - fromY));
      if (nextGains[b] !== value) {
        nextGains[b] = value;
        changed = true;
      }
    }
    activeBand = band;
    lastY = point.y;
    if (changed) commitGains(nextGains);
  }

  function handlePointerDown(event: PointerEvent) {
    if (event.button !== 0) return;
    event.preventDefault();
    dragging = true;
    activeBand = -1;
    applyPointer(event.clientX, event.clientY);
  }

  function handlePointerMove(event: PointerEvent) {
    if (!svgEl || dragging) return;
    hoverBand = bandAt(graphPoint(event.clientX, event.clientY).x);
  }

  function handlePointerUp() {
    dragging = false;
    activeBand = -1;
  }

  // The Qt widget keeps the drag while the pointer leaves the graph; window
  // listeners do the same here instead of relying on pointer capture.
  function handleWindowPointerMove(event: PointerEvent) {
    if (dragging) applyPointer(event.clientX, event.clientY);
  }

  function handleWindowPointerUp() {
    if (dragging) handlePointerUp();
  }

  function handleDoubleClick(event: MouseEvent) {
    if (!svgEl) return;
    const band = bandAt(graphPoint(event.clientX, event.clientY).x);
    if ((effects.gains[band] ?? 0) === 0) return;
    const nextGains = [...effects.gains];
    nextGains[band] = 0;
    commitGains(nextGains);
  }

  function applyPreset(name: string) {
    const curve = BUILTIN_PRESETS[name];
    if (!curve) return;
    selectedPreset = name;
    effects = { ...effects, preampDb: 0, gains: [...curve] };
    onEffectsChanged?.(effects);
  }

  function resetEffects() {
    selectedPreset = "Default";
    effects = {
      gains: Array(10).fill(0),
      preampDb: 0,
      tempoPercent: 100,
      pitchPercent: 0,
    };
    onEffectsChanged?.(effects);
  }

  const accentHex = $derived.by(() => {
    void themeStore.config;
    return themeColor("Accent");
  });
</script>

<svelte:window onpointermove={handleWindowPointerMove} onpointerup={handleWindowPointerUp} />

<div class="cui-panel cui-eq-panel {className}" data-cui-component="EqualizerPanel">
  <div class="cui-eq-header">
    <div class="cui-eq-preset">
      <ComboBox
        options={Object.keys(BUILTIN_PRESETS)}
        value={selectedPreset}
        placeholder="Custom"
        compact={true}
        onValueChange={applyPreset}
      />
    </div>
    <SmallButton onclick={resetEffects}>Reset</SmallButton>
    <SmallButton disabled={selectedPreset !== ""}>Save as...</SmallButton>
    <span class="cui-eq-spacer"></span>
    {#if showTempo}
      <div class="cui-eq-pop-host">
        <BadgeButton
          changesPending={effects.tempoPercent !== 100}
          onclick={() => {
            tempoOpen = !tempoOpen;
            pitchOpen = false;
          }}
        >
          Tempo
        </BadgeButton>
        {#if tempoOpen}
          <div class="cui-eq-popover-pos">
            <EffectSliderPopover
              bind:value={effects.tempoPercent}
              min={50}
              max={200}
              onValueChanged={() => onEffectsChanged?.(effects)}
            />
          </div>
        {/if}
      </div>
    {/if}
    {#if showPitch}
      <div class="cui-eq-pop-host">
        <BadgeButton
          changesPending={effects.pitchPercent !== 0}
          onclick={() => {
            pitchOpen = !pitchOpen;
            tempoOpen = false;
          }}
        >
          Pitch
        </BadgeButton>
        {#if pitchOpen}
          <div class="cui-eq-popover-pos">
            <EffectSliderPopover
              bind:value={effects.pitchPercent}
              min={-50}
              max={50}
              signedValue={true}
              onValueChanged={() => onEffectsChanged?.(effects)}
            />
          </div>
        {/if}
      </div>
    {/if}
    {#if showDownload}
      <SmallButton title="Download processed copy" onclick={() => onDownloadRequested?.()}>
        <Download size={13} />
      </SmallButton>
    {/if}
  </div>

  <div class="cui-eq-body">
    <div class="cui-eq-preamp">
      <span class="cui-eq-pre-val">
        {effects.preampDb > 0 ? `+${effects.preampDb}` : effects.preampDb}
      </span>
      <Slider
        bind:value={effects.preampDb}
        min={-12}
        max={12}
        step={1}
        vertical={true}
        onValueChange={() => onEffectsChanged?.(effects)}
      />
      <span class="cui-caption">Pre</span>
    </div>

    <!-- svelte-ignore a11y_no_static_element_interactions -->
    <svg
      bind:this={svgEl}
      class="cui-eq-graph"
      viewBox="0 0 {W} {H}"
      onpointerdown={handlePointerDown}
      onpointermove={handlePointerMove}
      onpointerleave={() => {
        if (!dragging) hoverBand = -1;
      }}
      ondblclick={handleDoubleClick}
    >
      {#each [12, 6, 0, -6, -12] as db}
        <line
          x1={PAD_L}
          y1={gainY(db)}
          x2={PAD_L + GW}
          y2={gainY(db)}
          stroke={db === 0 ? "var(--semantic-color-border-default)" : "var(--semantic-color-border-subtle)"}
          stroke-dasharray={db === 0 ? undefined : "3 3"}
          stroke-width="1"
        />
      {/each}

      {#each [12, 0, -12] as db}
        <text
          x={PAD_L - 5}
          y={gainY(db) + 3}
          text-anchor="end"
          fill="var(--semantic-color-text-secondary)"
          font-size="9"
        >
          {db > 0 ? `+${db}` : db}
        </text>
      {/each}

      {#each BANDS as freq, i}
        {@const highlighted = i === hoverBand || i === activeBand}
        {@const gain = effects.gains[i] ?? 0}
        <line
          x1={bandX(i)}
          y1={PAD_T}
          x2={bandX(i)}
          y2={PAD_T + GH}
          stroke={highlighted
            ? "var(--semantic-color-border-default)"
            : "var(--semantic-color-border-subtle)"}
          stroke-width="1"
        />
        <text
          x={bandX(i)}
          y="12"
          text-anchor="middle"
          fill={highlighted
            ? "var(--semantic-color-text-accent)"
            : gain !== 0
              ? "var(--semantic-color-text-primary)"
              : "var(--semantic-color-text-secondary)"}
          font-size="9"
          font-weight={highlighted || gain !== 0 ? "700" : "400"}
        >
          {gain > 0 ? `+${gain}` : gain}
        </text>
        <text
          x={bandX(i)}
          y={H - 5}
          text-anchor="middle"
          fill={highlighted
            ? "var(--semantic-color-text-accent)"
            : "var(--semantic-color-text-secondary)"}
          font-size="9"
          font-weight={highlighted ? "700" : "400"}
        >
          {freq}
        </text>
      {/each}

      <path d={curvePaths.fill} fill={accentHex} fill-opacity="0.18" />
      <path d={curvePaths.line} fill="none" stroke={accentHex} stroke-width="2" stroke-linecap="round" />

      {#each points as pt, i}
        {@const highlighted = i === hoverBand || i === activeBand}
        {#if highlighted}
          <circle cx={pt.x} cy={pt.y} r="8" fill={accentHex} fill-opacity="0.28" />
        {/if}
        <circle
          cx={pt.x}
          cy={pt.y}
          r={highlighted ? 5 : 4}
          fill={highlighted ? "var(--semantic-color-accent-hover)" : accentHex}
          stroke={highlighted
            ? "var(--semantic-color-text-primary)"
            : "var(--semantic-color-surface-default)"}
          stroke-width="1.5"
        />
      {/each}
    </svg>
  </div>
</div>

<style>
  .cui-eq-panel {
    padding: 8px 10px;
    display: flex;
    flex-direction: column;
    gap: 8px;
    width: 100%;
  }

  .cui-eq-header {
    display: flex;
    align-items: center;
    gap: 6px;
    flex-wrap: wrap;
  }

  .cui-eq-preset {
    width: 120px;
  }

  .cui-eq-spacer {
    flex: 1;
  }

  .cui-eq-pop-host {
    position: relative;
  }

  .cui-eq-popover-pos {
    position: absolute;
    top: calc(100% + 4px);
    right: 0;
    z-index: 250;
  }

  .cui-eq-body {
    display: flex;
    align-items: stretch;
    gap: 8px;
  }

  .cui-eq-preamp {
    display: flex;
    flex-direction: column;
    align-items: center;
    gap: 4px;
    width: 28px;
  }

  .cui-eq-pre-val {
    font-size: var(--semantic-font-size-2xs);
    font-weight: var(--primitive-font-weight-bold);
    color: var(--semantic-color-text-primary);
  }

  .cui-eq-graph {
    flex: 1;
    min-width: 0;
    height: 150px;
    background: var(--semantic-color-surface-default);
    border-radius: var(--primitive-radius-base);
    cursor: pointer;
    touch-action: none;
    box-shadow:
      inset 0 2px 5px rgba(0, 0, 0, 0.2),
      inset 0 -3px 8px rgba(0, 0, 0, 0.25);
  }
</style>
