<script lang="ts">
  import type { Snippet } from "svelte";

  type Props = {
    left?: Snippet;
    right?: Snippet;
    class?: string;
  };

  let { left, right, class: className = "" }: Props = $props();
</script>

<div class="cui-panel cui-footer-panel {className}" data-cui-component="FooterPanel">
  <div class="cui-footer-group">
    {@render left?.()}
  </div>
  <div class="cui-footer-spacer"></div>
  <div class="cui-footer-group">
    {@render right?.()}
  </div>
</div>

<style>
  .cui-footer-panel {
    display: flex;
    align-items: center;
    height: var(--component-button-height-compact);
    padding: var(--component-card-footer-padding-y) var(--component-card-footer-padding-x);
    min-width: 0;
  }

  .cui-footer-group {
    display: inline-flex;
    align-items: center;
    gap: var(--component-card-footer-spacing);
    min-width: 0;
  }

  .cui-footer-spacer {
    flex: 1;
  }
</style>
