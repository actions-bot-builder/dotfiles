<script lang="ts">
  import { Expand } from "@lucide/svelte";
  import FeedbackButton from "./FeedbackButton.svelte";
  import CodeTextEdit from "./CodeTextEdit.svelte";
  import Tree, { type TreeNode } from "./Tree.svelte";
  import PreviewDialog from "./PreviewDialog.svelte";

  type Props = {
    mode?: "message" | "text" | "image" | "directory";
    title?: string;
    text?: string;
    imageSrc?: string;
    message?: string;
    directoryNodes?: TreeNode[];
    headerVisible?: boolean;
    lineNumbersVisible?: boolean;
    placeholderText?: string;
    onCopy?: (text: string) => void;
    class?: string;
  };

  let {
    mode = "message",
    title = "",
    text = "",
    imageSrc = "",
    message = "",
    directoryNodes = [],
    headerVisible = true,
    lineNumbersVisible = true,
    placeholderText = "Select a file to preview",
    onCopy,
    class: className = "",
  }: Props = $props();

  let fullscreenOpen = $state(false);
</script>

<div class="cui-panel cui-preview-pane {className}" data-cui-component="FilePreviewPane">
  {#if headerVisible}
    <div class="cui-preview-header">
      <span class="cui-section-title cui-selectable">{title}</span>
      <div class="cui-preview-actions">
        {#if mode === "image" && imageSrc}
          <button
            type="button"
            class="cui-preview-icon-btn"
            title="Expand fullscreen"
            onclick={() => (fullscreenOpen = true)}
          >
            <Expand size={13} />
          </button>
        {/if}
        {#if mode === "text"}
          <FeedbackButton
            text="Copy text"
            feedbackText="Copied!"
            compact={true}
            onclick={() => onCopy?.(text)}
          />
        {/if}
      </div>
    </div>
  {/if}

  <div class="cui-preview-body">
    {#if mode === "text"}
      <CodeTextEdit value={text} readonly={true} {lineNumbersVisible} lineWrap={true} />
    {:else if mode === "image" && imageSrc}
      <button type="button" class="cui-preview-img-btn" onclick={() => (fullscreenOpen = true)}>
        <img src={imageSrc} alt={title} />
      </button>
    {:else if mode === "directory"}
      <Tree nodes={directoryNodes} />
    {:else}
      <div class="cui-preview-message">
        <span class="cui-caption">{message || placeholderText}</span>
      </div>
    {/if}
  </div>
</div>

{#if fullscreenOpen}
  <PreviewDialog bind:open={fullscreenOpen} {imageSrc} {title} />
{/if}

<style>
  .cui-preview-pane {
    display: flex;
    flex-direction: column;
    padding: 8px;
    gap: 6px;
    min-width: 240px;
    height: 100%;
    min-height: 0;
  }

  .cui-preview-header {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: 8px;
  }

  .cui-preview-actions {
    display: inline-flex;
    align-items: center;
    gap: 4px;
  }

  .cui-preview-icon-btn {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    width: 22px;
    height: 22px;
    color: var(--semantic-color-text-secondary);
  }

  .cui-preview-body {
    flex: 1;
    min-height: 0;
    display: flex;
    flex-direction: column;
  }

  .cui-preview-img-btn {
    flex: 1;
    display: flex;
    align-items: center;
    justify-content: center;
    overflow: hidden;
  }

  .cui-preview-img-btn img {
    max-width: 100%;
    max-height: 100%;
    object-fit: contain;
  }

  .cui-preview-message {
    flex: 1;
    display: flex;
    align-items: center;
    justify-content: center;
    text-align: center;
    padding: 12px;
  }
</style>
