<script lang="ts">
  type Props = {
    title: string;
    description?: string;
    onclick?: () => void;
    class?: string;
  };

  let { title, description = "", onclick, class: className = "" }: Props = $props();
</script>

<!-- QCommandLinkButton's Fusion face: a full-width flat panel with the title
     above the description and no arrow or outline. -->
<button
  type="button"
  class="cui-cmd-link {className}"
  data-cui-component="CommandLinkButton"
  {onclick}
>
  <span class="cui-cmd-title">{title}</span>
  {#if description}
    <span class="cui-cmd-description cui-caption">{description}</span>
  {/if}
</button>

<style>
  .cui-cmd-link {
    display: flex;
    flex-direction: column;
    align-items: flex-start;
    justify-content: flex-start;
    gap: var(--primitive-spacing-2);
    width: 100%;
    min-height: 60px;
    padding: var(--primitive-spacing-12) var(--primitive-spacing-16);
    border: 0;
    border-radius: 0;
    background: var(--semantic-color-surface-button);
    text-align: left;
    transition: background-color var(--primitive-motion-duration-hover) ease;
  }

  .cui-cmd-link:hover {
    background: var(--semantic-color-surface-selection-hover);
  }

  .cui-cmd-title {
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-base);
    font-weight: var(--primitive-font-weight-bold);
  }

  .cui-cmd-description {
    color: var(--semantic-color-text-secondary);
    font-size: var(--semantic-font-size-xs);
  }
</style>
