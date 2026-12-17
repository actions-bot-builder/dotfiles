<script module lang="ts">
  export interface ShortcutEntry {
    keys: string;
    description: string;
  }
</script>

<script lang="ts">
  import Dialog from "./Dialog.svelte";
  import Button from "./Button.svelte";

  type Props = {
    open?: boolean;
    title?: string;
    entries: ShortcutEntry[];
  };

  let { open = $bindable(false), title = "Keyboard Shortcuts", entries }: Props = $props();
</script>

<Dialog bind:open {title}>
  <div class="cui-shortcut-grid">
    {#each entries as entry (entry.keys + entry.description)}
      <kbd class="cui-shortcut-key">{entry.keys}</kbd>
      <span class="cui-shortcut-desc">{entry.description}</span>
    {/each}
  </div>
  {#snippet footer()}
    <Button onclick={() => (open = false)}>Close</Button>
  {/snippet}
</Dialog>

<style>
  .cui-shortcut-grid {
    display: grid;
    grid-template-columns: auto 1fr;
    column-gap: 14px;
    row-gap: 8px;
    padding: 6px;
    align-items: center;
  }

  .cui-shortcut-key {
    text-align: right;
    font-family: var(--primitive-font-family-mono);
    font-weight: var(--primitive-font-weight-bold);
    color: var(--semantic-color-text-primary);
  }

  .cui-shortcut-desc {
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-xs);
  }
</style>
