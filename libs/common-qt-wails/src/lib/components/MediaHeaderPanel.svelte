<script lang="ts">
  import { currentScoreColor, currentScoreInkColor, themeStore } from "../utilities/theme.svelte";

  type Props = {
    layout?: "beside" | "above";
    posterSrc?: string;
    posterBg?: string;
    posterPlaceholder?: string;
    posterWidth?: number;
    posterHeight?: number;
    synopsis?: string;
    scorePercent?: number;
    onPosterClick?: () => void;
    class?: string;
  };

  let {
    layout = "beside",
    posterSrc = "",
    posterBg = "",
    posterPlaceholder = "[No artwork]",
    posterWidth = 140,
    posterHeight = 200,
    synopsis = "",
    scorePercent = 0,
    onPosterClick,
    class: className = "",
  }: Props = $props();

  const scoreColors = $derived.by(() => {
    void themeStore.config;
    return {
      bg: currentScoreColor(scorePercent / 10),
      fg: currentScoreInkColor(scorePercent / 10),
    };
  });
</script>

<div
  class="cui-media-header {className}"
  data-cui-component="MediaHeaderPanel"
  data-layout={layout}
>
  <button
    type="button"
    class="cui-panel cui-media-hdr-poster"
    style:width="{posterWidth}px"
    style:height="{posterHeight}px"
    style:background-color={posterBg || undefined}
    onclick={() => onPosterClick?.()}
  >
    {#if posterSrc}
      <img src={posterSrc} alt="" />
    {:else if !posterBg}
      <span class="cui-caption">{posterPlaceholder}</span>
    {/if}
    {#if scorePercent > 0}
      <span
        class="cui-media-hdr-score"
        style:background-color={scoreColors.bg}
        style:color={scoreColors.fg}
      >
        {scorePercent}%
      </span>
    {/if}
  </button>

  <textarea
    readonly
    class="cui-panel cui-media-hdr-synopsis cui-selectable"
    style:height={layout === "beside" ? `${posterHeight}px` : "84px"}
    value={synopsis}
    placeholder="Synopsis will appear here…"
  ></textarea>
</div>

<style>
  .cui-media-header {
    display: flex;
    flex-direction: row;
    gap: 10px;
    align-items: flex-start;
    width: 100%;
  }

  .cui-media-header[data-layout="above"] {
    flex-direction: column;
    align-items: center;
    gap: 8px;
  }

  .cui-media-hdr-poster {
    position: relative;
    display: flex;
    align-items: center;
    justify-content: center;
    overflow: hidden;
    flex-shrink: 0;
  }

  .cui-media-hdr-poster img {
    width: 100%;
    height: 100%;
    object-fit: cover;
  }

  .cui-media-hdr-score {
    position: absolute;
    top: 8px;
    right: 8px;
    width: 34px;
    height: 34px;
    border-radius: 50%;
    display: inline-flex;
    align-items: center;
    justify-content: center;
    border: 2px solid var(--semantic-color-surface-default);
    font-size: var(--semantic-font-size-2xs);
    font-weight: var(--primitive-font-weight-bold);
  }

  .cui-media-hdr-synopsis {
    flex: 1;
    width: 100%;
    padding: 8px;
    border: none;
    outline: none;
    resize: none;
    color: var(--semantic-color-text-secondary);
    font-size: var(--semantic-font-size-sm);
    line-height: 1.4;
  }
</style>
