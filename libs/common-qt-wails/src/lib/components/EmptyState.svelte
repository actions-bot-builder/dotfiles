<script lang="ts">
  import type { Snippet } from "svelte";
  import Button from "./Button.svelte";

  type Props = {
    title?: string;
    message?: string;
    actionLabel?: string;
    centered?: boolean;
    icon?: Snippet;
    onAction?: () => void;
    class?: string;
  };

  let {
    title = "",
    message = "",
    actionLabel = "",
    centered = true,
    icon,
    onAction,
    class: className = "",
  }: Props = $props();
</script>

<div
  class="cui-empty-state {className}"
  data-cui-component="EmptyState"
  data-centered={centered ? "true" : "false"}
>
  {#if icon}
    <div class="cui-empty-icon">{@render icon()}</div>
  {/if}
  {#if title}
    <div class="cui-empty-title">{title}</div>
  {/if}
  {#if message}
    <div class="cui-empty-message">{message}</div>
  {/if}
  {#if actionLabel}
    <div>
      <Button onclick={() => onAction?.()}>{actionLabel}</Button>
    </div>
  {/if}
</div>

<style>
  .cui-empty-state {
    display: flex;
    flex-direction: column;
    align-items: center;
    padding: 12px;
    gap: 8px;
    text-align: center;
    height: 100%;
  }

  .cui-empty-state[data-centered="true"] {
    justify-content: center;
  }

  .cui-empty-icon {
    color: var(--semantic-color-text-secondary);
  }

  .cui-empty-title {
    color: var(--semantic-color-text-secondary);
    font-size: var(--semantic-font-size-xs);
    font-weight: var(--primitive-font-weight-bold);
  }

  .cui-empty-message {
    color: var(--semantic-color-text-secondary);
    font-size: var(--semantic-font-size-xs);
  }
</style>
