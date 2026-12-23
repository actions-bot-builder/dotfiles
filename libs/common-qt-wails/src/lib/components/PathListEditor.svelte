<script lang="ts">
  import { FolderOpen, Plus, X } from "@lucide/svelte";
  import TextInput from "./TextInput.svelte";
  import SmallButton from "./SmallButton.svelte";

  type Props = {
    title?: string;
    hint?: string;
    paths?: string[];
    placeholder?: string;
    mode?: "rows" | "list";
    viewHeight?: number;
    validatePath?: (path: string) => boolean;
    onBrowse?: (startPath: string) => Promise<string | null | undefined>;
    onPathsChanged?: (paths: string[]) => void;
    class?: string;
  };

  let {
    title = "",
    hint = "",
    paths = $bindable([]),
    placeholder = "Enter folder path (e.g. ~/Videos)…",
    mode = "rows",
    viewHeight = 96,
    validatePath,
    onBrowse,
    onPathsChanged,
    class: className = "",
  }: Props = $props();

  let newPath = $state("");
  let selectedListIndex = $state(-1);
  let history = $state<string[][]>([[...paths]]);
  let historyIdx = $state(0);

  function recordHistory(next: string[]) {
    const snap = [...next];
    const trimmed = history.slice(0, historyIdx + 1);
    trimmed.push(snap);
    if (trimmed.length > 100) trimmed.shift();
    history = trimmed;
    historyIdx = trimmed.length - 1;
  }

  function applyPaths(next: string[]) {
    paths = next;
    recordHistory(next);
    onPathsChanged?.(next);
  }

  function undo() {
    if (historyIdx <= 0) return;
    historyIdx -= 1;
    paths = [...(history[historyIdx] ?? [])];
    onPathsChanged?.(paths);
  }

  function redo() {
    if (historyIdx >= history.length - 1) return;
    historyIdx += 1;
    paths = [...(history[historyIdx] ?? [])];
    onPathsChanged?.(paths);
  }

  function addPath(raw: string) {
    const trimmed = raw.trim();
    if (!trimmed || paths.includes(trimmed)) return;
    applyPaths([...paths, trimmed]);
    newPath = "";
  }

  function removeAt(idx: number) {
    applyPaths(paths.filter((_, i) => i !== idx));
  }

  function updateAt(idx: number, value: string) {
    const next = [...paths];
    next[idx] = value;
    applyPaths(next);
  }

  async function browseAdd() {
    if (!onBrowse) return;
    const chosen = await onBrowse(newPath);
    if (chosen) addPath(chosen);
  }

  function isValid(path: string): boolean {
    if (validatePath) return validatePath(path);
    return path.startsWith("/") || path.startsWith("~/");
  }

  function handleKeyDown(e: KeyboardEvent) {
    if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === "z") {
      e.preventDefault();
      if (e.shiftKey) redo();
      else undo();
    } else if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === "y") {
      e.preventDefault();
      redo();
    }
  }
</script>

<!-- svelte-ignore a11y_no_static_element_interactions -->
<div class="cui-path-list {className}" data-cui-component="PathListEditor" onkeydown={handleKeyDown}>
  {#if title}
    <div class="cui-section-title">{title}</div>
  {/if}
  {#if hint}
    <div class="cui-hint">{hint}</div>
  {/if}

  <div class="cui-panel cui-path-scroll" style:height="{viewHeight}px">
    {#if mode === "rows"}
      {#each paths as p, idx (idx)}
        {@const valid = isValid(p)}
        <div class="cui-path-item">
          <div class="cui-path-edit-wrap">
            <TextInput
              value={p}
              compact={true}
              validation={valid ? "none" : "error"}
              title={valid ? `Valid directory:\n${p}` : `Path does not exist on disk:\n${p}`}
              oninput={(e) => updateAt(idx, e.currentTarget.value)}
            />
            <button
              type="button"
              class="cui-path-remove-dot"
              title="Remove this folder"
              aria-label="Remove {p}"
              onclick={() => removeAt(idx)}
            >
              <X size={10} strokeWidth={2.5} />
            </button>
          </div>
        </div>
      {/each}
    {:else}
      {#each paths as p, idx (idx)}
        <button
          type="button"
          class="cui-path-list-row"
          data-selected={idx === selectedListIndex}
          data-invalid={!isValid(p)}
          onclick={() => (selectedListIndex = idx)}
        >
          {p}
        </button>
      {/each}
    {/if}
  </div>

  <div class="cui-path-add-row">
    <TextInput
      bind:value={newPath}
      compact={true}
      {placeholder}
      onReturn={() => addPath(newPath)}
    />
    <SmallButton
      title="Browse filesystem for folder…"
      aria-label="Browse folder"
      onclick={browseAdd}
    >
      <FolderOpen size={14} />
    </SmallButton>
    <SmallButton
      title="Add folder to the list"
      aria-label="Add folder"
      onclick={() => addPath(newPath)}
    >
      <Plus size={14} />
    </SmallButton>
    {#if mode === "list"}
      <SmallButton
        onclick={() => {
          if (selectedListIndex >= 0 && selectedListIndex < paths.length) {
            removeAt(selectedListIndex);
            selectedListIndex = -1;
          }
        }}
      >
        - Remove
      </SmallButton>
    {/if}
  </div>
</div>

<style>
  .cui-path-list {
    display: flex;
    flex-direction: column;
    gap: 4px;
    width: 100%;
  }

  .cui-path-scroll {
    padding: 4px;
    display: flex;
    flex-direction: column;
    gap: 2px;
    overflow-y: auto;
  }

  .cui-path-item {
    display: flex;
    align-items: center;
  }

  .cui-path-edit-wrap {
    position: relative;
    width: 100%;
    display: flex;
    align-items: center;
  }

  .cui-path-remove-dot {
    position: absolute;
    right: 4px;
    display: inline-flex;
    align-items: center;
    justify-content: center;
    width: 16px;
    height: 16px;
    border-radius: 50%;
    background: var(--semantic-color-accent-danger);
    color: var(--semantic-color-text-on-accent);
    z-index: 3;
  }

  .cui-path-list-row {
    text-align: left;
    padding: 3px 6px;
    border-radius: var(--primitive-radius-xs);
    font-size: var(--semantic-font-size-xs);
    color: var(--semantic-color-text-primary);
  }

  .cui-path-list-row[data-invalid="true"] {
    color: var(--semantic-color-accent-danger-hover);
  }

  .cui-path-list-row[data-selected="true"] {
    background: var(--semantic-color-surface-selection);
  }

  .cui-path-add-row {
    display: flex;
    align-items: center;
    gap: 4px;
  }
</style>
