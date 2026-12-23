<script lang="ts">
  import {
    Button,
    ColorSwatchButton,
    Dialog,
    FormField,
    NumberInput,
    SmallButton,
    cloneThemeConfig,
    defaultThemeConfig,
    diffThemeConfigs,
    EDITOR_TOKENS,
    themeStore,
    type ThemeConfig,
  } from "commonui-svelte";

  type Props = {
    open?: boolean;
    onStatus?: (message: string, isError?: boolean) => void;
  };

  let { open = $bindable(false), onStatus }: Props = $props();

  let draft = $state<ThemeConfig>(cloneThemeConfig(themeStore.config));
  let undoStack = $state<ThemeConfig[]>([]);
  let redoStack = $state<ThemeConfig[]>([]);
  let baseline = $state<ThemeConfig>(defaultThemeConfig());
  let diffOpen = $state(false);

  const changes = $derived(diffThemeConfigs(baseline, draft));

  function applyNext(next: ThemeConfig, label: string) {
    undoStack = [...undoStack.slice(-49), cloneThemeConfig(draft)];
    redoStack = [];
    draft = cloneThemeConfig(next);
    themeStore.apply(draft);
    onStatus?.(label);
  }

  function undo() {
    const prev = undoStack[undoStack.length - 1];
    if (!prev) return;
    redoStack = [...redoStack, cloneThemeConfig(draft)];
    undoStack = undoStack.slice(0, -1);
    draft = cloneThemeConfig(prev);
    themeStore.apply(draft);
  }

  function redo() {
    const next = redoStack[redoStack.length - 1];
    if (!next) return;
    undoStack = [...undoStack, cloneThemeConfig(draft)];
    redoStack = redoStack.slice(0, -1);
    draft = cloneThemeConfig(next);
    themeStore.apply(draft);
  }

  function resetToDefaults() {
    applyNext(defaultThemeConfig(), "Theme reset to Palette defaults (not saved)");
  }
</script>

<Dialog bind:open title="Theme editor" description="Every change is previewed instantly.">
  <div class="theme-ed">
    <div class="theme-ed__metrics">
      <FormField label="Base font size:">
        <NumberInput
          bind:value={draft.base_font_px}
          min={9}
          max={24}
          suffix=" px"
          compact
          onchange={() => themeStore.apply(draft)}
        />
      </FormField>
      <FormField label="Corner radius:">
        <NumberInput
          bind:value={draft.corner_radius_px}
          min={0}
          max={24}
          suffix=" px"
          compact
          onchange={() => themeStore.apply(draft)}
        />
      </FormField>
      <FormField label="Control height:">
        <NumberInput
          bind:value={draft.control_height_px}
          min={16}
          max={48}
          suffix=" px"
          compact
          onchange={() => themeStore.apply(draft)}
        />
      </FormField>
    </div>

    <div class="cui-section-title">Colours</div>
    <div class="theme-ed__colors">
      {#each EDITOR_TOKENS as token (token.name)}
        <span class="cui-caption">{token.label}</span>
        <ColorSwatchButton
          color={draft.colors[token.name] ?? ""}
          showColorText
          pickerTitle={`Choose ${token.label}`}
          onColorChanged={(nextColor) => {
            const next = cloneThemeConfig(draft);
            next.colors[token.name] = nextColor;
            applyNext(next, `Change ${token.label}`);
          }}
        />
      {/each}
    </div>
  </div>

  {#snippet footer()}
    <SmallButton disabled={undoStack.length === 0} onclick={undo}>Undo</SmallButton>
    <SmallButton disabled={redoStack.length === 0} onclick={redo}>Redo</SmallButton>
    <Button compact variant="danger" onclick={resetToDefaults}>Reset to Defaults</Button>
    <Button
      compact
      variant="success"
      disabled={changes.length === 0}
      onclick={() => (diffOpen = true)}
    >
      Save theme…
    </Button>
  {/snippet}
</Dialog>

{#if diffOpen}
  <Dialog bind:open={diffOpen} title="Save theme" description={`${changes.length} setting(s) changed.`}>
    <div class="theme-ed__diff">
      {#each changes as change (change.label)}
        <span>{change.label}</span>
        <span class="cui-mono">{change.before}</span>
        <span class="cui-mono">{change.after}</span>
      {/each}
    </div>
    {#snippet footer()}
      <Button compact onclick={() => (diffOpen = false)}>Cancel</Button>
      <Button
        compact
        variant="success"
        onclick={() => {
          baseline = cloneThemeConfig(draft);
          diffOpen = false;
          onStatus?.("Theme changes applied");
        }}
      >
        Apply
      </Button>
    {/snippet}
  </Dialog>
{/if}

<style>
  .theme-ed {
    display: flex;
    flex-direction: column;
    gap: var(--primitive-spacing-8);
    max-height: 420px;
    overflow-y: auto;
  }

  .theme-ed__metrics {
    display: grid;
    grid-template-columns: repeat(3, minmax(0, 1fr));
    gap: var(--primitive-spacing-6);
  }

  .theme-ed__colors {
    display: grid;
    grid-template-columns: 1fr 120px;
    align-items: center;
    gap: var(--primitive-spacing-4) var(--primitive-spacing-8);
  }

  .theme-ed__diff {
    display: grid;
    grid-template-columns: 1fr auto auto;
    gap: var(--primitive-spacing-4) var(--primitive-spacing-8);
    font-size: var(--semantic-font-size-xs);
  }
</style>
