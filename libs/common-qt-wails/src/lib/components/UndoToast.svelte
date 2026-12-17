<script lang="ts">
  import Button from "./Button.svelte";

  type Props = {
    title: string;
    onUndo?: () => void;
    onDismiss?: () => void;
    class?: string;
  };

  let { title, onUndo, onDismiss, class: className = "" }: Props = $props();
</script>

<div class="cui-undo-toast {className}" data-cui-component="UndoToast">
  <div class="cui-undo-stripe" aria-hidden="true"></div>
  <div class="cui-undo-content">
    <span class="cui-undo-label">
      Removed <strong>{title}</strong>
    </span>
    <Button
      variant="gold"
      compact={true}
      onclick={() => {
        onUndo?.();
        onDismiss?.();
      }}
    >
      Undo
    </Button>
  </div>
</div>

<style>
  .cui-undo-toast {
    display: flex;
    height: var(--component-popover-toast-min-height);
    border-radius: var(--component-popover-toast-radius);
    background: var(--semantic-color-surface-default);
    overflow: hidden;
    box-shadow:
      inset 0 2px 5px rgba(0, 0, 0, 0.2),
      inset 0 -3px 8px rgba(0, 0, 0, 0.25);
  }

  .cui-undo-stripe {
    width: var(--component-popover-toast-accent-width);
    background: var(--semantic-color-accent-danger);
    flex-shrink: 0;
  }

  .cui-undo-content {
    flex: 1;
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: 10px;
    padding: 2px 6px;
  }

  .cui-undo-label {
    font-size: var(--semantic-font-size-sm);
    color: var(--semantic-color-text-primary);
  }
</style>
