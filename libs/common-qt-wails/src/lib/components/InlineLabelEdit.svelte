<script lang="ts">
  import TextInput from "./TextInput.svelte";

  type Props = {
    value?: string;
    placeholder?: string;
    onFinished?: (value: string) => void;
    class?: string;
  };

  let {
    value = $bindable(""),
    placeholder = "Name",
    onFinished,
    class: className = "",
  }: Props = $props();

  let editing = $state(false);
  let draft = $state("");
  let inputEl = $state<HTMLInputElement | null>(null);

  function startEdit() {
    draft = value;
    editing = true;
    queueMicrotask(() => {
      inputEl?.focus();
      inputEl?.select();
    });
  }

  function commit() {
    if (!editing) return;
    value = draft;
    editing = false;
    onFinished?.(value);
  }

  function cancel() {
    editing = false;
  }
</script>

<div class="cui-inline-label {className}" data-cui-component="InlineLabelEdit">
  {#if editing}
    <TextInput
      bind:value={draft}
      bind:inputEl
      tightInset={true}
      {placeholder}
      onblur={commit}
      onkeydown={(e) => {
        if (e.key === "Enter") {
          e.preventDefault();
          commit();
        } else if (e.key === "Escape") {
          e.preventDefault();
          cancel();
        }
      }}
    />
  {:else}
    <!-- svelte-ignore a11y_no_noninteractive_tabindex -->
    <div
      class="cui-inline-display"
      role="button"
      tabindex={0}
      ondblclick={startEdit}
      onkeydown={(e) => {
        if (e.key === "Enter" || e.key === "F2") {
          e.preventDefault();
          startEdit();
        }
      }}
      title="Double-click to rename"
    >
      {value || placeholder}
    </div>
  {/if}
</div>

<style>
  .cui-inline-label {
    width: 100%;
    min-width: 0;
  }

  .cui-inline-display {
    padding: 3px 4px;
    border-radius: var(--primitive-radius-xs);
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-base);
    cursor: text;
    user-select: text;
  }

  .cui-inline-display:hover {
    background: var(--semantic-color-surface-elevated);
  }
</style>
