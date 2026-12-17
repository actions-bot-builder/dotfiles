<script lang="ts">
  import type { Snippet } from "svelte";

  type Props = {
    label?: string;
    hint?: string;
    children?: Snippet;
    class?: string;
  };

  let { label = "", hint = "", children, class: className = "" }: Props = $props();
</script>

<div class="cui-form-field {className}" data-cui-component="FormField">
  {#if label}
    <div class="cui-section-title">{label}</div>
  {/if}
  {#if hint}
    <div class="cui-hint cui-form-hint">{hint}</div>
  {/if}
  <div class="cui-form-content">
    {@render children?.()}
  </div>
</div>

<style>
  .cui-form-field {
    display: flex;
    flex-direction: column;
    gap: 3px;
    min-width: 0;
  }

  .cui-form-hint {
    padding-left: var(--semantic-geometry-hint-indent-px);
  }

  .cui-form-content {
    display: flex;
    align-items: center;
    min-width: 0;
  }
</style>
