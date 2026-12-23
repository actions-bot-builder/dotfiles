<script lang="ts">
  import type { Snippet } from "svelte";

  export type StatusSeverity = "neutral" | "success" | "warning" | "error";

  type Props = {
    message?: string;
    severity?: StatusSeverity;
    right?: Snippet;
    class?: string;
  };

  let {
    message = "Ready",
    severity = "neutral",
    right,
    class: className = "",
  }: Props = $props();
</script>

<footer
  class="cui-statusbar {className}"
  data-cui-component="StatusBar"
  data-severity={severity}
>
  <span class="cui-statusbar__message">{message}</span>
  <div class="cui-statusbar__right">
    {@render right?.()}
  </div>
</footer>

<style>
  .cui-statusbar {
    display: flex;
    align-items: center;
    gap: var(--primitive-spacing-8);
    height: 22px;
    padding-inline: var(--primitive-spacing-8);
    background: var(--semantic-color-surface-elevated);
    border-top: var(--semantic-geometry-border-width) solid
      var(--semantic-color-border-subtle);
    font-size: var(--semantic-font-size-xs);
    color: var(--semantic-color-text-secondary);
  }

  .cui-statusbar__message {
    flex: 1 1 auto;
    min-width: 0;
    padding-inline: var(--primitive-spacing-4);
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .cui-statusbar[data-severity="success"] .cui-statusbar__message {
    color: var(--semantic-color-accent-success-hover);
  }

  .cui-statusbar[data-severity="warning"] .cui-statusbar__message {
    color: var(--semantic-color-accent-warning-hover);
  }

  .cui-statusbar[data-severity="error"] .cui-statusbar__message {
    color: var(--semantic-color-accent-danger-hover);
  }

  .cui-statusbar__right {
    display: inline-flex;
    align-items: center;
    gap: var(--primitive-spacing-6);
    flex-shrink: 0;
  }
</style>
