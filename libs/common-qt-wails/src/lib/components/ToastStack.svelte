<script lang="ts">
  import type { Snippet } from "svelte";

  type Props = {
    children?: Snippet;
  };

  let { children }: Props = $props();
</script>

<!-- The gallery's toast stack: anchored to the window's bottom-right corner with
     the token's own spacing, newest at the bottom. -->
<div class="cui-toast-stack" aria-live="polite">
  {#if children}
    {@render children()}
  {/if}
</div>

<style>
  .cui-toast-stack {
    position: fixed;
    right: var(--component-popover-toast-margin);
    bottom: var(--component-popover-toast-margin);
    z-index: 60;
    display: flex;
    flex-direction: column;
    gap: var(--component-popover-toast-stack-spacing);
    pointer-events: none;
  }

  .cui-toast-stack > :global(*) {
    pointer-events: auto;
  }
</style>
