<script lang="ts">
  import type { Snippet } from "svelte";

  type Props = {
    title?: string;
    developmentBuild?: boolean;
    iconSrc?: string;
    icon?: Snippet;
    maximized?: boolean;
    draggable?: boolean;
    onMinimize?: () => void;
    onToggleMaximize?: () => void;
    onClose?: () => void;
    class?: string;
  };

  let {
    title = "Style Debugger",
    developmentBuild = false,
    iconSrc = "",
    icon,
    maximized = false,
    draggable = true,
    onMinimize,
    onToggleMaximize,
    onClose,
    class: className = "",
  }: Props = $props();

  const displayTitle = $derived(
    developmentBuild && title.length > 0 && !title.endsWith(" (DEVELOPMENT)")
      ? `${title} (DEVELOPMENT)`
      : title,
  );
</script>

<!-- svelte-ignore a11y_no_static_element_interactions -->
<header
  class="cui-titlebar {className}"
  data-cui-component="WindowTitleBar"
  data-maximized={maximized ? "true" : "false"}
  style:--wails-draggable={draggable ? "drag" : undefined}
  ondblclick={(event) => {
    if ((event.target as HTMLElement | null)?.closest(".cui-titlebar__controls")) return;
    onToggleMaximize?.();
  }}
>
  <div class="cui-titlebar__icon" aria-hidden="true">
    {#if icon}
      {@render icon()}
    {:else if iconSrc}
      <img src={iconSrc} alt="" width="16" height="16" />
    {/if}
  </div>

  <div class="cui-titlebar__title" title={displayTitle}>{displayTitle}</div>

  <div
    class="cui-titlebar__controls"
    style:--wails-draggable="no-drag"
  >
    <button
      type="button"
      class="cui-titlebar__btn"
      aria-label="Minimize window"
      title="Minimize window"
      onclick={() => onMinimize?.()}
    >
      <svg width="16" height="16" viewBox="0 0 16 16" aria-hidden="true">
        <line
          x1="3"
          y1="11.5"
          x2="13"
          y2="11.5"
          stroke="currentColor"
          stroke-width="1.6"
          stroke-linecap="round"
        />
      </svg>
    </button>
    <button
      type="button"
      class="cui-titlebar__btn"
      aria-label={maximized ? "Restore window" : "Maximize window"}
      title={maximized ? "Restore window" : "Maximize window"}
      onclick={() => onToggleMaximize?.()}
    >
      {#if maximized}
        <svg width="16" height="16" viewBox="0 0 16 16" aria-hidden="true">
          <rect
            x="5"
            y="3.5"
            width="8"
            height="8"
            rx="2"
            fill="none"
            stroke="currentColor"
            stroke-width="1.6"
          />
          <path
            d="M3 6 V12.5 H9.5"
            fill="none"
            stroke="currentColor"
            stroke-width="1.6"
            stroke-linecap="round"
            stroke-linejoin="round"
          />
        </svg>
      {:else}
        <svg width="16" height="16" viewBox="0 0 16 16" aria-hidden="true">
          <rect
            x="3"
            y="3"
            width="10"
            height="10"
            rx="2"
            fill="none"
            stroke="currentColor"
            stroke-width="1.6"
          />
        </svg>
      {/if}
    </button>
    <button
      type="button"
      class="cui-titlebar__btn cui-titlebar__btn--close"
      aria-label="Close window"
      title="Close window"
      onclick={() => onClose?.()}
    >
      <svg width="16" height="16" viewBox="0 0 16 16" aria-hidden="true">
        <path
          d="M3.5 3.5 L12.5 12.5 M12.5 3.5 L3.5 12.5"
          fill="none"
          stroke="currentColor"
          stroke-width="1.6"
          stroke-linecap="round"
        />
      </svg>
    </button>
  </div>
</header>

<style>
  /* Matches CommonUi::StylePrivate::ClientTitleBar in client_window_chrome.cpp:
     24px elevated bar, 16px left icon at 8px inset, 11px semibold centred title,
     and three 32x24 touching control cells on the right. */
  .cui-titlebar {
    position: relative;
    display: flex;
    align-items: center;
    flex: 0 0 auto;
    height: var(--component-window-titlebar-height);
    background: var(--semantic-color-surface-elevated);
    border-radius: var(--component-window-corner-radius)
      var(--component-window-corner-radius) 0 0;
    user-select: none;
    overflow: hidden;
  }

  .cui-titlebar[data-maximized="true"] {
    border-radius: 0;
  }

  .cui-titlebar__icon {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    flex: 0 0 auto;
    width: var(--component-window-icon-size);
    height: var(--component-window-icon-size);
    margin-left: var(--component-window-titlebar-side-inset);
    pointer-events: none;
  }

  .cui-titlebar__icon :global(svg),
  .cui-titlebar__icon img {
    width: var(--component-window-icon-size);
    height: var(--component-window-icon-size);
    display: block;
  }

  .cui-titlebar__title {
    position: absolute;
    left: 96px;
    right: 96px;
    text-align: center;
    font-size: var(--component-window-titlebar-font-size);
    font-weight: var(--primitive-font-weight-semibold);
    color: var(--semantic-color-text-primary);
    white-space: nowrap;
    overflow: hidden;
    text-overflow: ellipsis;
    pointer-events: none;
  }

  .cui-titlebar__controls {
    display: flex;
    align-items: stretch;
    gap: 0;
    margin-left: auto;
    height: 100%;
    flex-shrink: 0;
  }

  .cui-titlebar__btn {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    width: calc(
      var(--component-window-button-size) + 2 * var(--component-window-titlebar-side-inset)
    );
    height: var(--component-window-titlebar-height);
    color: var(--semantic-color-text-primary);
    background: transparent;
    cursor: pointer;
  }

  .cui-titlebar__btn:hover {
    background: var(--semantic-color-surface-selection);
  }

  .cui-titlebar__btn:active {
    background: var(--semantic-color-surface-selection-hover);
  }

  .cui-titlebar__btn--close:hover {
    color: var(--semantic-color-accent-danger);
  }
</style>
