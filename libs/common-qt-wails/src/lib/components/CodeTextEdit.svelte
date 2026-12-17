<script lang="ts">
  import FindBar from "./FindBar.svelte";

  type Props = {
    value?: string;
    readonly?: boolean;
    lineNumbersVisible?: boolean;
    lineWrap?: boolean;
    fontSizePx?: number;
    highlightedHtml?: string;
    onChange?: (value: string) => void;
    class?: string;
  };

  let {
    value = $bindable(""),
    readonly = false,
    lineNumbersVisible = true,
    lineWrap = false,
    fontSizePx,
    highlightedHtml = "",
    onChange,
    class: className = "",
  }: Props = $props();

  let findOpen = $state(false);
  let findQuery = $state("");
  let currentMatch = $state(0);

  const lines = $derived(value.split("\n"));
  const matches = $derived.by(() => {
    if (!findQuery) return [] as number[];
    const lower = value.toLowerCase();
    const needle = findQuery.toLowerCase();
    const out: number[] = [];
    let pos = 0;
    while (true) {
      const idx = lower.indexOf(needle, pos);
      if (idx === -1) break;
      out.push(idx);
      pos = idx + needle.length;
    }
    return out;
  });

  function handleKeyDown(e: KeyboardEvent) {
    if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === "f") {
      e.preventDefault();
      findOpen = true;
    }
  }
</script>

<!-- svelte-ignore a11y_no_static_element_interactions -->
<div
  class="cui-panel cui-code-edit {className}"
  data-cui-component="CodeTextEdit"
  style:--cui-code-size={fontSizePx ? `${fontSizePx}px` : "var(--semantic-geometry-code-font-px)"}
  onkeydown={handleKeyDown}
>
  <div class="cui-code-find-pos">
    <FindBar
      bind:open={findOpen}
      bind:query={findQuery}
      matchCount={matches.length}
      {currentMatch}
      onSearch={() => (currentMatch = 0)}
      onNext={() => {
        if (matches.length > 0) currentMatch = (currentMatch + 1) % matches.length;
      }}
      onPrev={() => {
        if (matches.length > 0) {
          currentMatch = (currentMatch - 1 + matches.length) % matches.length;
        }
      }}
    />
  </div>

  <div class="cui-code-scroll">
    {#if lineNumbersVisible}
      <div class="cui-code-gutter" aria-hidden="true">
        {#each lines as _, idx (idx)}
          <div>{idx + 1}</div>
        {/each}
      </div>
    {/if}

    <div class="cui-code-surface">
      {#if highlightedHtml && readonly}
        <pre class="cui-code-pre cui-selectable" data-wrap={lineWrap ? "true" : "false"}>{@html highlightedHtml}</pre>
      {:else if highlightedHtml}
        <div class="cui-code-layered">
          <pre class="cui-code-pre cui-code-overlay" data-wrap={lineWrap ? "true" : "false"} aria-hidden="true">{@html highlightedHtml}</pre>
          <textarea
            bind:value
            {readonly}
            spellcheck={false}
            class="cui-code-textarea cui-code-transparent"
            data-wrap={lineWrap ? "true" : "false"}
            oninput={() => onChange?.(value)}
          ></textarea>
        </div>
      {:else}
        <textarea
          bind:value
          {readonly}
          spellcheck={false}
          class="cui-code-textarea"
          data-wrap={lineWrap ? "true" : "false"}
          oninput={() => onChange?.(value)}
        ></textarea>
      {/if}
    </div>
  </div>
</div>

<style>
  .cui-code-edit {
    position: relative;
    display: flex;
    flex-direction: column;
    width: 100%;
    height: 100%;
    min-height: 90px;
    overflow: hidden;
  }

  .cui-code-find-pos {
    position: absolute;
    top: 8px;
    right: 12px;
    z-index: 20;
  }

  .cui-code-scroll {
    display: flex;
    flex: 1;
    min-height: 0;
    overflow: auto;
    font-family: var(--primitive-font-family-mono);
    font-size: var(--cui-code-size);
    line-height: 1.45;
  }

  .cui-code-gutter {
    padding: 8px 8px 8px 6px;
    border-right: 1px solid var(--semantic-color-border-subtle);
    background: var(--semantic-color-surface-default);
    color: var(--semantic-color-text-dim);
    font-size: 0.78em;
    line-height: 1.86;
    text-align: right;
    user-select: none;
    flex-shrink: 0;
  }

  .cui-code-surface {
    position: relative;
    flex: 1;
    min-width: 0;
  }

  .cui-code-layered {
    position: relative;
    min-height: 100%;
  }

  .cui-code-pre,
  .cui-code-textarea {
    margin: 0;
    padding: 8px;
    width: 100%;
    min-height: 100%;
    border: none;
    outline: none;
    resize: none;
    background: transparent;
    color: var(--semantic-color-text-primary);
    font-family: var(--primitive-font-family-mono);
    font-size: var(--cui-code-size);
    line-height: 1.45;
    tab-size: 4;
    white-space: pre;
    overflow-wrap: normal;
  }

  .cui-code-pre[data-wrap="true"],
  .cui-code-textarea[data-wrap="true"] {
    white-space: pre-wrap;
    overflow-wrap: anywhere;
  }

  .cui-code-overlay {
    pointer-events: none;
  }

  .cui-code-transparent {
    position: absolute;
    inset: 0;
    color: transparent;
    caret-color: var(--semantic-color-text-primary);
  }
</style>
