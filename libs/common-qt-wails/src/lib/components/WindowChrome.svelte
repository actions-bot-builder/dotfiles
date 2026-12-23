<script lang="ts">
  import type { Snippet } from "svelte";
  import WindowTitleBar from "./WindowTitleBar.svelte";

  type Props = {
    title?: string;
    developmentBuild?: boolean;
    iconSrc?: string;
    icon?: Snippet;
    maximized?: boolean;
    resizable?: boolean;
    onMinimize?: () => void;
    onToggleMaximize?: () => void;
    onClose?: () => void;
    menubar?: Snippet;
    toolbar?: Snippet;
    statusbar?: Snippet;
    children?: Snippet;
    class?: string;
  };

  let {
    title = "Style Debugger",
    developmentBuild = false,
    iconSrc = "",
    icon,
    maximized = false,
    resizable = true,
    onMinimize,
    onToggleMaximize,
    onClose,
    menubar,
    toolbar,
    statusbar,
    children,
    class: className = "",
  }: Props = $props();
</script>

<div
  class="cui-window-chrome {className}"
  data-cui-component="WindowChrome"
  data-maximized={maximized ? "true" : "false"}
>
  <WindowTitleBar
    {title}
    {developmentBuild}
    {iconSrc}
    {icon}
    {maximized}
    {onMinimize}
    {onToggleMaximize}
    {onClose}
  />

  {#if menubar}
    <div class="cui-window-chrome__menubar">{@render menubar()}</div>
  {/if}

  {#if toolbar}
    <div class="cui-window-chrome__toolbar">{@render toolbar()}</div>
  {/if}

  <div class="cui-window-chrome__body">
    {@render children?.()}
  </div>

  {#if statusbar}
    <div class="cui-window-chrome__statusbar">{@render statusbar()}</div>
  {/if}

  {#if resizable && !maximized}
    <div class="cui-resize cui-resize--n" style:--wails-resize="top" aria-hidden="true"></div>
    <div class="cui-resize cui-resize--s" style:--wails-resize="bottom" aria-hidden="true"></div>
    <div class="cui-resize cui-resize--w" style:--wails-resize="left" aria-hidden="true"></div>
    <div class="cui-resize cui-resize--e" style:--wails-resize="right" aria-hidden="true"></div>
    <div class="cui-resize cui-resize--nw" style:--wails-resize="top-left" aria-hidden="true"></div>
    <div class="cui-resize cui-resize--ne" style:--wails-resize="top-right" aria-hidden="true"></div>
    <div class="cui-resize cui-resize--sw" style:--wails-resize="bottom-left" aria-hidden="true"></div>
    <div class="cui-resize cui-resize--se" style:--wails-resize="bottom-right" aria-hidden="true"></div>
  {/if}
</div>

<style>
  .cui-window-chrome {
    position: relative;
    display: flex;
    flex-direction: column;
    width: 100%;
    height: 100vh;
    min-height: 0;
    background: var(--semantic-color-surface-window);
    border: 1px solid var(--semantic-color-border-subtle);
    border-radius: var(--component-window-corner-radius);
    overflow: hidden;
  }

  .cui-window-chrome[data-maximized="true"] {
    border: none;
    border-radius: 0;
  }

  .cui-window-chrome__menubar,
  .cui-window-chrome__toolbar,
  .cui-window-chrome__statusbar {
    flex: 0 0 auto;
  }

  .cui-window-chrome__body {
    flex: 1 1 auto;
    min-height: 0;
    display: flex;
    flex-direction: column;
    overflow: hidden;
  }

  .cui-resize {
    position: fixed;
    z-index: 90;
    --wails-draggable: no-drag;
  }

  .cui-resize--n {
    top: 0;
    left: var(--component-window-resize-inset);
    right: var(--component-window-resize-inset);
    height: var(--component-window-resize-inset);
    cursor: n-resize;
  }

  .cui-resize--s {
    bottom: 0;
    left: var(--component-window-resize-inset);
    right: var(--component-window-resize-inset);
    height: var(--component-window-resize-inset);
    cursor: s-resize;
  }

  .cui-resize--w {
    top: var(--component-window-resize-inset);
    bottom: var(--component-window-resize-inset);
    left: 0;
    width: var(--component-window-resize-inset);
    cursor: w-resize;
  }

  .cui-resize--e {
    top: var(--component-window-resize-inset);
    bottom: var(--component-window-resize-inset);
    right: 0;
    width: var(--component-window-resize-inset);
    cursor: e-resize;
  }

  .cui-resize--nw {
    top: 0;
    left: 0;
    width: var(--component-window-resize-inset);
    height: var(--component-window-resize-inset);
    cursor: nw-resize;
  }

  .cui-resize--ne {
    top: 0;
    right: 0;
    width: var(--component-window-resize-inset);
    height: var(--component-window-resize-inset);
    cursor: ne-resize;
  }

  .cui-resize--sw {
    bottom: 0;
    left: 0;
    width: var(--component-window-resize-inset);
    height: var(--component-window-resize-inset);
    cursor: sw-resize;
  }

  .cui-resize--se {
    bottom: 0;
    right: 0;
    width: var(--component-window-resize-inset);
    height: var(--component-window-resize-inset);
    cursor: se-resize;
  }
</style>
