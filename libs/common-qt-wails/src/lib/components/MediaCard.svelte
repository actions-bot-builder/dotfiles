<script lang="ts">
  import type { Snippet } from "svelte";
  import { currentScoreColor, currentScoreInkColor, themeStore } from "../utilities/theme.svelte";

  type Props = {
    posterSrc?: string;
    posterBg?: string;
    posterPlaceholder?: string;
    posterWidth?: number;
    posterHeight?: number;
    scorePercent?: number;
    children?: Snippet;
    onclick?: () => void;
    class?: string;
  };

  let {
    posterSrc = "",
    posterBg = "",
    posterPlaceholder = "[No artwork]",
    posterWidth = 188,
    posterHeight = 266,
    scorePercent = 0,
    children,
    onclick,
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

<!-- svelte-ignore a11y_no_noninteractive_tabindex -->
<div
  class="cui-media-card {className}"
  data-cui-component="MediaCard"
  role={onclick ? "button" : undefined}
  tabindex={onclick ? 0 : undefined}
  {onclick}
  onkeydown={(e) => {
    if (onclick && (e.key === "Enter" || e.key === " ")) {
      e.preventDefault();
      onclick();
    }
  }}
>
  <div
    class="cui-panel cui-media-poster"
    style:width="{posterWidth}px"
    style:height="{posterHeight}px"
    style:background-color={posterBg || undefined}
  >
    {#if posterSrc}
      <img src={posterSrc} alt="" />
    {:else if !posterBg}
      <span class="cui-caption">{posterPlaceholder}</span>
    {/if}
    {#if scorePercent > 0}
      <span
        class="cui-media-score"
        style:background-color={scoreColors.bg}
        style:color={scoreColors.fg}
      >
        {scorePercent}%
      </span>
    {/if}
  </div>
  <div class="cui-media-content">
    {@render children?.()}
  </div>
</div>

<style>
  .cui-media-card {
    display: inline-flex;
    flex-direction: column;
    align-items: center;
    gap: 8px;
    padding: 8px 8px 10px;
    border-radius: var(--component-card-radius);
    background: var(--semantic-color-surface-elevated);
    cursor: pointer;
    transition: background-color var(--primitive-motion-duration-hover) ease;
  }

  .cui-media-card:hover {
    background: var(--semantic-color-surface-raised);
  }

  .cui-media-poster {
    position: relative;
    display: flex;
    align-items: center;
    justify-content: center;
    overflow: hidden;
    flex-shrink: 0;
  }

  .cui-media-poster img {
    width: 100%;
    height: 100%;
    object-fit: cover;
  }

  .cui-media-score {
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

  .cui-media-content {
    display: flex;
    flex-direction: column;
    align-items: center;
    gap: 2px;
    width: 100%;
  }
</style>
