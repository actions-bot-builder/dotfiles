<script lang="ts">
  type Props = {
    open?: boolean;
    imageSrc?: string;
    title?: string;
    subtitle?: string;
  };

  let {
    open = $bindable(false),
    imageSrc = "",
    title = "Preview",
    subtitle = "Click or press Esc to close",
  }: Props = $props();
</script>

<svelte:window
  onkeydown={(e) => {
    if (open && (e.key === "Escape" || e.key === " ")) {
      e.preventDefault();
      open = false;
    }
  }}
/>

{#if open}
  <!-- svelte-ignore a11y_click_events_have_key_events -->
  <!-- svelte-ignore a11y_no_static_element_interactions -->
  <div class="cui-preview-overlay" onclick={() => (open = false)}>
    <div class="cui-preview-frame">
      {#if imageSrc}
        <img src={imageSrc} alt={title} />
      {:else}
        <div class="cui-preview-placeholder">
          <div class="cui-preview-title">{title}</div>
          <div class="cui-preview-sub">{subtitle}</div>
        </div>
      {/if}
    </div>
  </div>
{/if}

<style>
  .cui-preview-overlay {
    position: fixed;
    inset: 0;
    z-index: 600;
    background: rgba(0, 0, 0, 0.72);
    display: flex;
    align-items: center;
    justify-content: center;
    cursor: pointer;
  }

  .cui-preview-frame {
    max-width: 82vw;
    max-height: 88vh;
    border-radius: 8px;
    overflow: hidden;
    box-shadow: 0 12px 32px rgba(0, 0, 0, 0.6);
  }

  .cui-preview-frame img {
    display: block;
    max-width: 82vw;
    max-height: 88vh;
    object-fit: contain;
  }

  .cui-preview-placeholder {
    width: 640px;
    height: 480px;
    background: var(--semantic-color-surface-focused);
    display: flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    gap: 12px;
  }

  .cui-preview-title {
    font-size: 20px;
    font-weight: var(--primitive-font-weight-bold);
    color: var(--semantic-color-accent-primary);
  }

  .cui-preview-sub {
    font-size: var(--semantic-font-size-base);
    color: var(--semantic-color-text-primary);
  }
</style>
