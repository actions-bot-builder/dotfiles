<script lang="ts">
  type Props = {
    title?: string;
    hint?: string;
    value?: string;
    placeholder?: string;
    height?: number;
    gripVisible?: boolean;
    readonly?: boolean;
    onChange?: (text: string) => void;
    class?: string;
  };

  let {
    title = "",
    hint = "",
    value = $bindable(""),
    placeholder = "",
    height = $bindable(100),
    gripVisible = true,
    readonly = false,
    onChange,
    class: className = "",
  }: Props = $props();

  let dragging = $state(false);
  let dragStartY = 0;
  let dragStartHeight = 0;

  function onPointerDown(e: PointerEvent) {
    if (e.button !== 0) return;
    dragging = true;
    dragStartY = e.clientY;
    dragStartHeight = height;
    (e.currentTarget as HTMLElement).setPointerCapture?.(e.pointerId);
  }

  function onPointerMove(e: PointerEvent) {
    if (!dragging) return;
    height = Math.max(45, dragStartHeight + (e.clientY - dragStartY));
  }

  function onPointerUp() {
    dragging = false;
  }
</script>

<div class="cui-resizable-text {className}" data-cui-component="ResizableTextEdit">
  {#if title}
    <div class="cui-section-title">{title}</div>
  {/if}
  {#if hint}
    <div class="cui-hint">{hint}</div>
  {/if}

  <div class="cui-editor-stack">
    <textarea
      bind:value
      {placeholder}
      {readonly}
      class="cui-textarea"
      data-grip-bottom={gripVisible ? "true" : "false"}
      style:height="{height}px"
      oninput={() => onChange?.(value)}
    ></textarea>
    {#if gripVisible}
      <!-- svelte-ignore a11y_no_static_element_interactions -->
      <div
        class="cui-resize-grip"
        title="Drag to resize editor"
        onpointerdown={onPointerDown}
        onpointermove={onPointerMove}
        onpointerup={onPointerUp}
      >
        <span class="cui-grip-line"></span>
        <span class="cui-grip-dots">
          <span></span>
          <span></span>
          <span></span>
        </span>
        <span class="cui-grip-line"></span>
      </div>
    {/if}
  </div>
</div>

<style>
  .cui-resizable-text {
    display: flex;
    flex-direction: column;
    gap: 2px;
    width: 100%;
  }

  .cui-editor-stack {
    display: flex;
    flex-direction: column;
    width: 100%;
  }

  .cui-textarea {
    width: 100%;
    padding: 8px;
    border: none;
    outline: none;
    resize: none;
    border-radius: var(--component-input-radius);
    background: var(--semantic-color-surface-default);
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-base);
    line-height: 1.35;
    box-shadow:
      inset 0 2px 5px rgba(0, 0, 0, 0.2),
      inset 0 -3px 8px rgba(0, 0, 0, 0.25);
    white-space: pre;
    overflow: auto;
  }

  .cui-textarea[data-grip-bottom="true"] {
    border-bottom-left-radius: 0;
    border-bottom-right-radius: 0;
  }

  .cui-textarea:focus {
    background: var(--semantic-color-surface-input);
  }

  .cui-textarea::placeholder {
    color: var(--semantic-color-text-dim);
  }

  .cui-resize-grip {
    display: flex;
    align-items: center;
    height: var(--component-card-splitter-grip-extent);
    cursor: row-resize;
    user-select: none;
  }

  .cui-grip-line {
    flex: 1;
    height: 1px;
    background: var(--semantic-color-border-default);
  }

  .cui-grip-dots {
    display: inline-flex;
    align-items: center;
    gap: 2px;
    padding-inline: 5px;
  }

  .cui-grip-dots span {
    width: 2px;
    height: 2px;
    border-radius: 50%;
    background: var(--semantic-color-border-hover);
  }
</style>
