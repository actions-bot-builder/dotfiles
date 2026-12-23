<script lang="ts">
  import type { Snippet } from "svelte";

  type Props = {
    children?: Snippet;
    class?: string;
  };

  let { children, class: className = "" }: Props = $props();
</script>

<div class="cui-toolbar {className}" data-cui-component="ToolBar" role="toolbar">
  {@render children?.()}
</div>

<style>
  .cui-toolbar {
    display: flex;
    align-items: center;
    gap: var(--primitive-spacing-4);
    padding: var(--primitive-spacing-4) var(--primitive-spacing-8);
    background: var(--semantic-color-surface-window);
  }
</style>
