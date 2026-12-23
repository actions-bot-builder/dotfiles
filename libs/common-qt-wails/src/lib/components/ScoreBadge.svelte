<script lang="ts">
  import { currentScoreColor, currentScoreInkColor, themeStore } from "../utilities/theme.svelte";

  type Props = {
    score?: number;
    label?: string;
    class?: string;
  };

  let { score = 0, label = "", class: className = "" }: Props = $props();

  let fill = $derived.by(() => {
    void themeStore.config;
    return currentScoreColor(score);
  });
  let ink = $derived.by(() => {
    void themeStore.config;
    return currentScoreInkColor(score);
  });
</script>

<span
  class="cui-score {className}"
  data-cui-component="ScoreBadge"
  style:--cui-score-fill={fill}
  style:--cui-score-ink={ink}
  data-empty={score <= 0}
>
  {label || score.toFixed(1)}
</span>

<style>
  /* ScoreBadge: the band chooses the fill and the ink; the pill carries the
     quiet panel shading the C++ label paints (drawInsetShadow at 0.45). */
  .cui-score {
    position: relative;
    display: inline-flex;
    align-items: center;
    justify-content: center;
    min-width: 34px;
    height: 18px;
    padding: var(--component-badge-score-padding-y) var(--component-badge-score-padding-x);
    border-radius: var(--component-badge-radius);
    background: var(--cui-score-fill);
    color: var(--cui-score-ink);
    font-size: var(--semantic-font-size-xs);
    font-weight: var(--primitive-font-weight-bold);
    font-variant-numeric: tabular-nums;
    white-space: nowrap;
    user-select: text;
  }

  .cui-score::before {
    content: "";
    position: absolute;
    inset: 0;
    border-radius: inherit;
    box-shadow:
      inset 0 5px 5px -3px rgb(0 0 0 / 0.09),
      inset 0 -10px 10px -8px rgb(0 0 0 / 0.11);
    pointer-events: none;
  }
</style>
