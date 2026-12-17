<script lang="ts">
  import type { Snippet } from "svelte";

  type Props = {
    borderColor?: string;
    children?: Snippet;
    class?: string;
  };

  let { borderColor = "", children, class: className = "" }: Props = $props();
</script>

<div
  class="cui-popover-frame cui-popover-card {className}"
  data-cui-component="PopoverCard"
  style:border-color={borderColor || undefined}
>
  {@render children?.()}
</div>

<style>
  .cui-popover-card {
    position: relative;
  }
</style>
