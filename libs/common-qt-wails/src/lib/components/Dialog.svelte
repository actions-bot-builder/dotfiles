<script lang="ts">
  import { Dialog } from "bits-ui";
  import type { Snippet } from "svelte";

  type Props = {
    open?: boolean;
    title: string;
    description?: string;
    footer?: Snippet;
    children?: Snippet;
    onOpenChange?: (open: boolean) => void;
  };

  let {
    open = $bindable(false),
    title,
    description = "",
    footer,
    children,
    onOpenChange,
  }: Props = $props();
</script>

<Dialog.Root bind:open {onOpenChange}>
  <Dialog.Portal>
    <Dialog.Overlay class="cui-dialog__scrim" />
    <Dialog.Content class="cui-dialog">
      <header class="cui-dialog__titlebar">
        <Dialog.Title class="cui-dialog__title">{title}</Dialog.Title>
        <Dialog.Close class="cui-dialog__close" aria-label="Close dialog">×</Dialog.Close>
      </header>
      <div class="cui-dialog__body">
        {#if description}
          <Dialog.Description class="cui-dialog__description">{description}</Dialog.Description>
        {/if}
        {#if children}
          {@render children()}
        {/if}
      </div>
      {#if footer}
        <footer class="cui-dialog__footer">{@render footer()}</footer>
      {/if}
    </Dialog.Content>
  </Dialog.Portal>
</Dialog.Root>

<style>
  /* QDialog in the pane skin: a raised card with a 24px title row, the window
     background behind a hairline, and a footer strip for the buttons. */
  :global(.cui-dialog__scrim) {
    position: fixed;
    inset: 0;
    z-index: 50;
    background: rgb(0 0 0 / 0.45);
  }

  :global(.cui-dialog) {
    position: fixed;
    top: 50%;
    left: 50%;
    z-index: 51;
    display: flex;
    flex-direction: column;
    width: min(460px, calc(100vw - 48px));
    max-height: calc(100vh - 96px);
    transform: translate(-50%, -50%);
    border: var(--semantic-geometry-border-width) solid var(--semantic-color-border-default);
    border-radius: var(--component-card-radius);
    background: var(--semantic-color-surface-default);
    box-shadow: 0 12px 32px rgb(0 0 0 / 0.45);
    overflow: hidden;
  }

  .cui-dialog__titlebar {
    display: flex;
    align-items: center;
    gap: var(--primitive-spacing-8);
    height: var(--component-window-titlebar-height);
    padding-inline: var(--component-window-titlebar-side-inset);
    background: var(--semantic-color-surface-elevated);
    border-bottom: var(--semantic-geometry-border-width) solid
      var(--semantic-color-border-subtle);
  }

  :global(.cui-dialog__title) {
    flex: 1 1 auto;
    font-size: var(--component-window-titlebar-font-size);
    font-weight: var(--primitive-font-weight-semibold);
    color: var(--semantic-color-text-primary);
    text-align: center;
  }

  :global(.cui-dialog__close) {
    width: 22px;
    height: 22px;
    color: var(--semantic-color-text-secondary);
    font-size: var(--semantic-font-size-lg);
    line-height: 1;
  }

  :global(.cui-dialog__close:hover) {
    color: var(--semantic-color-accent-danger);
  }

  .cui-dialog__body {
    display: flex;
    flex-direction: column;
    gap: var(--primitive-spacing-8);
    padding: var(--primitive-spacing-12);
    overflow: auto;
  }

  :global(.cui-dialog__description) {
    color: var(--semantic-color-text-secondary);
    font-size: var(--semantic-font-size-sm);
  }

  .cui-dialog__footer {
    display: flex;
    justify-content: flex-end;
    gap: var(--primitive-spacing-6);
    padding: var(--primitive-spacing-8) var(--primitive-spacing-12);
    background: var(--semantic-color-surface-elevated);
    border-top: var(--semantic-geometry-border-width) solid
      var(--semantic-color-border-subtle);
  }
</style>
