<script lang="ts">
  import type { Snippet } from "svelte";

  type Props = {
    heading?: string;
    body?: string;
    accent?: string;
    footer?: Snippet;
    children?: Snippet;
  };

  let { heading = "", body = "", accent = "transparent", footer, children }: Props = $props();
</script>

<section class="cui-card" style:--cui-card-accent={accent}>
  <div class="cui-card__shade" aria-hidden="true"></div>
  <div class="cui-card__stripe" aria-hidden="true"></div>
  <div class="cui-card__content">
    {#if heading}
      <h2 class="cui-card__heading">{heading}</h2>
    {/if}
    {#if body}
      <p class="cui-card__body">{body}</p>
    {/if}
    {#if children}
      {@render children()}
    {/if}
  </div>
  {#if footer}
    <div class="cui-card__footer">{@render footer()}</div>
  {/if}
</section>

<style>
  .cui-card {
    position: relative;
    background: var(--semantic-color-surface-default);
    border: var(--semantic-geometry-border-width) solid var(--component-card-border-color);
    border-radius: var(--component-card-radius);
    overflow: hidden;
  }

  .cui-card__shade {
    position: absolute;
    inset: 0 0 auto 0;
    height: 4px;
    background: linear-gradient(180deg, rgb(0 0 0 / 0.2), rgb(0 0 0 / 0));
    pointer-events: none;
  }

  .cui-card__stripe {
    position: absolute;
    inset: 0 auto 0 0;
    width: var(--component-card-accent-stripe-width);
    background: var(--cui-card-accent);
  }

  .cui-card__content {
    display: flex;
    flex-direction: column;
    gap: var(--primitive-spacing-6);
    padding: var(--primitive-spacing-12);
  }

  .cui-card__heading {
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-base);
    font-weight: var(--primitive-font-weight-semibold);
  }

  .cui-card__body {
    color: var(--semantic-color-text-secondary);
    font-size: var(--semantic-font-size-xs);
  }

  .cui-card__footer {
    display: flex;
    align-items: center;
    gap: var(--component-card-footer-spacing);
    padding: var(--component-card-footer-padding-y) var(--component-card-footer-padding-x);
    border-top: var(--semantic-geometry-border-width) solid
      var(--semantic-color-border-subtle);
  }
</style>
