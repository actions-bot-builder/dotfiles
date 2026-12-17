<script lang="ts">
  import { Tooltip } from "bits-ui";
  import type { Snippet } from "svelte";

  type Props = {
    text: string;
    delay?: number;
    children?: Snippet;
  };

  let { text, delay = 400, children }: Props = $props();
</script>

<Tooltip.Provider delayDuration={delay}>
  <Tooltip.Root>
    <Tooltip.Trigger class="cui-tooltip__trigger">
      {#if children}
        {@render children()}
      {/if}
    </Tooltip.Trigger>
    <Tooltip.Portal>
      <Tooltip.Content class="cui-tooltip" sideOffset={6}>
        {text}
        <Tooltip.Arrow class="cui-tooltip__arrow" />
      </Tooltip.Content>
    </Tooltip.Portal>
  </Tooltip.Root>
</Tooltip.Provider>

<style>
  :global(.cui-tooltip__trigger) {
    display: inline-flex;
    align-items: center;
  }

  :global(.cui-tooltip) {
    z-index: 70;
    max-width: 280px;
    padding: var(--primitive-spacing-4) var(--primitive-spacing-8);
    border: var(--semantic-geometry-border-width) solid var(--semantic-color-border-default);
    border-radius: var(--primitive-radius-sm);
    background: var(--semantic-color-surface-combo-popup-background);
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-xs);
    box-shadow: 0 6px 16px rgb(0 0 0 / 0.35);
  }

  :global(.cui-tooltip__arrow) {
    fill: var(--semantic-color-surface-combo-popup-background);
  }
</style>
