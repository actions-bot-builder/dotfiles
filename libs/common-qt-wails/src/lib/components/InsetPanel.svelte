<script lang="ts">
  import type { Snippet } from "svelte";

  type Props = {
    children?: Snippet;
    class?: string;
  };

  let { children, class: className = "" }: Props = $props();
</script>

<div class="cui-panel cui-inset-panel {className}" data-cui-component="InsetPanel">
  {@render children?.()}
</div>

<style>
  .cui-inset-panel {
    display: flex;
    align-items: center;
    height: var(--component-button-height-compact);
    padding: var(--component-card-footer-padding-y) var(--component-card-footer-padding-x);
    gap: var(--component-card-footer-spacing);
    min-width: 0;
  }
</style>
