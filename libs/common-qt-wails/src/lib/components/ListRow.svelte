<script lang="ts">
  import Badge from "./Badge.svelte";
  import { rowHeight } from "../utilities/metrics";

  type Props = {
    title: string;
    subtitle?: string;
    tag?: string;
    selected?: boolean;
    alternate?: boolean;
    height?: number;
    onclick?: () => void;
  };

  let {
    title,
    subtitle = "",
    tag = "",
    selected = false,
    alternate = false,
    height = rowHeight.medium,
    onclick,
  }: Props = $props();
</script>

{#snippet content()}
  <span class="cui-listrow__title">{title}</span>
  {#if subtitle}
    <span class="cui-listrow__subtitle">{subtitle}</span>
  {/if}
  {#if tag}
    <span class="cui-listrow__tag">
      <Badge text={tag} variant={selected ? "success" : "neutral"} compact />
    </span>
  {/if}
{/snippet}

<!-- StandardListItemDelegate: a 36px list row - the title in the body face,
     the subtitle one scale down in the muted ink, both left at the 8px gutter,
     with a hairline under the row. No leading swatch and no status pill unless
     the caller asks for a tag. A clickable row is a button, not a div with a
     tabindex, so the role and the focus stop agree. -->
{#if onclick}
  <button
    type="button"
    class="cui-listrow"
    data-selected={selected}
    data-alternate={alternate}
    style:height="{height}px"
    {onclick}
  >
    {@render content()}
  </button>
{:else}
  <div
    class="cui-listrow"
    data-selected={selected}
    data-alternate={alternate}
    style:height="{height}px"
  >
    {@render content()}
  </div>
{/if}

<style>
  .cui-listrow {
    position: relative;
    display: block;
    width: 100%;
    padding-inline: var(--primitive-spacing-8);
    background: var(--semantic-color-surface-default);
    color: inherit;
    font: inherit;
    text-align: left;
    outline: none;
  }

  .cui-listrow[data-alternate="true"] {
    background: var(--component-table-row-alternate-bg);
  }

  .cui-listrow:hover {
    background: var(--semantic-color-surface-row-hover);
  }

  .cui-listrow[data-selected="true"] {
    background: var(--semantic-color-surface-selection);
  }

  .cui-listrow__title {
    display: block;
    padding-top: 3px;
    height: 18px;
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-base);
    line-height: 18px;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .cui-listrow__subtitle {
    display: block;
    height: 16px;
    color: var(--semantic-color-text-secondary);
    font-size: var(--semantic-font-size-xs);
    line-height: 16px;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .cui-listrow[data-selected="true"] .cui-listrow__subtitle {
    color: var(--semantic-color-text-primary);
  }

  .cui-listrow__tag {
    position: absolute;
    top: 50%;
    right: var(--primitive-spacing-8);
    transform: translateY(-50%);
  }

  /* CE_ItemViewItem's hairline, absent under the selected row. */
  .cui-listrow::after {
    content: "";
    position: absolute;
    left: 0;
    right: 0;
    bottom: 0;
    height: var(--semantic-geometry-border-width);
    background: var(--semantic-color-border-subtle);
  }

  .cui-listrow[data-selected="true"]::after {
    display: none;
  }

  .cui-listrow:focus-visible {
    outline: var(--component-button-focus-ring-width) solid
      var(--semantic-color-accent-primary);
    outline-offset: calc(-1 * var(--component-button-focus-ring-width));
  }
</style>
