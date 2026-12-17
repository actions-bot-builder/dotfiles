<script lang="ts">
  import {
    Badge,
    Button,
    ColorField,
    ComboBox,
    GroupBox,
    NumberInput,
    ScoreBadge,
    Slider,
    TagBadge,
    TextInput,
    contrastRatio,
    currentTagStyle,
    defaultThemeConfig,
    formatScore,
    themeStore,
    tokens,
    type ThemeConfig,
  } from "commonui-svelte";

  // The calculator works on resolved token colours, so a ratio shown here is
  // the ratio the shipped theme actually has.
  const swatches = [
    { value: "text.primary", label: "Text primary", colour: tokens["semantic.color.text.primary"] },
    { value: "text.on-accent", label: "Text on accent", colour: tokens["semantic.color.text.on-accent"] },
    { value: "accent.primary", label: "Accent primary", colour: tokens["semantic.color.accent.primary"] },
    { value: "accent.success", label: "Accent success", colour: tokens["semantic.color.accent.success"] },
    { value: "accent.warning", label: "Accent warning", colour: tokens["semantic.color.accent.warning"] },
    { value: "accent.danger", label: "Accent danger", colour: tokens["semantic.color.accent.danger"] },
    { value: "surface.window", label: "Surface window", colour: tokens["semantic.color.surface.window"] },
    { value: "surface.default", label: "Surface default", colour: tokens["semantic.color.surface.default"] },
  ];

  const options = swatches.map(({ value, label }) => ({ value, label }));

  let score = $state(7.25);
  let foreground = $state("text.primary");
  let background = $state("surface.window");
  let tag = $state("ambient");

  let foregroundColour = $derived(swatches.find((entry) => entry.value === foreground)?.colour ?? "#ffffff");
  let backgroundColour = $derived(swatches.find((entry) => entry.value === background)?.colour ?? "#000000");
  let ratio = $derived(contrastRatio(foregroundColour, backgroundColour));

  // WCAG 2.1: AA is 4.5:1 for body text, AAA is 7:1.
  let passesAA = $derived(ratio >= 4.5);
  let passesAAA = $derived(ratio >= 7);

  let draftTheme = $state<ThemeConfig>(defaultThemeConfig());

  function applyLiveTheme() {
    themeStore.apply(draftTheme);
  }

  function resetLiveTheme() {
    draftTheme = defaultThemeConfig();
    themeStore.apply(draftTheme);
  }
</script>

<div class="theme">
  <GroupBox title="Score Preview">
    <div class="score">
      <ScoreBadge {score} />
      <span class="score__value">{formatScore(score)}</span>
    </div>
    <Slider bind:value={score} min={0} max={10} step={0.25} label="Score" />
    <span class="cui-caption">The slider drives the badge and its label, as the Qt tab does.</span>
  </GroupBox>

  <GroupBox title="Contrast Calculator">
    <div class="pickers">
      <div class="picker">
        <span class="cui-caption">Foreground</span>
        <ComboBox bind:value={foreground} options={options} label="Foreground colour" />
      </div>
      <div class="picker">
        <span class="cui-caption">Background</span>
        <ComboBox bind:value={background} options={options} label="Background colour" />
      </div>
    </div>

    <div
      class="sample"
      style:background={backgroundColour}
      style:color={foregroundColour}
      data-preview
    >
      <span class="sample__title">Sample text</span>
      <span class="sample__body">The quick brown fox jumps over the lazy dog.</span>
    </div>

    <div class="verdict">
      <span class="verdict__ratio">{ratio.toFixed(2)}:1</span>
      <Badge text={passesAA ? "AA" : "AA fails"} variant={passesAA ? "success" : "danger"} />
      <Badge text={passesAAA ? "AAA" : "AAA fails"} variant={passesAAA ? "success" : "danger"} />
      <span class="cui-caption">WCAG 2.1 body text: AA 4.5:1, AAA 7:1.</span>
    </div>
  </GroupBox>

  <GroupBox title="Tag Preview">
    <TextInput bind:value={tag} placeholder="Tag label" clearable />
    <div class="tag-row">
      {#if tag.trim() !== ""}
        {@const style = currentTagStyle(tag)}
        <TagBadge {tag} />
        <span class="cui-caption">{style.bg.toUpperCase()} · {style.text.toUpperCase()}</span>
      {:else}
        <span class="cui-caption">Type a label to preview its stable tag colour.</span>
      {/if}
    </div>
    <div class="tag-row">
      {#each ["ANIME", "MOVIE", "COMEDY", "THRILLER", "DRAMA", "SCI-FI", "URGENT", "CUSTOM"] as sampleTag (sampleTag)}
        <TagBadge tag={sampleTag} />
      {/each}
    </div>
    <span class="cui-caption"
      >Uses getTagStyle() — the exact 64-bit FNV-1a + SplitMix64 hash from Qt theme_store.cpp.</span
    >
  </GroupBox>

  <GroupBox title="Live Theme Overrides">
    <div class="theme-grid">
      <span class="cui-caption">Accent</span>
      <ColorField
        color={draftTheme.colors.accent}
        onColorChanged={(next) => {
          if (next) {
            draftTheme.colors.accent = next;
            applyLiveTheme();
          }
        }}
      />
      <span class="cui-caption">Window</span>
      <ColorField
        color={draftTheme.colors.window}
        onColorChanged={(next) => {
          if (next) {
            draftTheme.colors.window = next;
            applyLiveTheme();
          }
        }}
      />
      <span class="cui-caption">Base font</span>
      <NumberInput
        bind:value={draftTheme.base_font_px}
        min={9}
        max={24}
        suffix=" px"
        compact
        label="Base font size"
      />
      <span class="cui-caption">Corner radius</span>
      <NumberInput
        bind:value={draftTheme.corner_radius_px}
        min={0}
        max={24}
        suffix=" px"
        compact
        label="Corner radius"
      />
    </div>
    <div class="cui-cluster">
      <Button compact variant="primary" onclick={applyLiveTheme}>Apply Live</Button>
      <Button compact variant="muted" onclick={resetLiveTheme}>Reset to Defaults</Button>
    </div>
  </GroupBox>
</div>

<style>
  .theme {
    display: grid;
    grid-template-columns: repeat(auto-fit, minmax(380px, 1fr));
    gap: var(--primitive-spacing-12);
    align-items: start;
    padding: var(--primitive-spacing-12);
  }

  .score {
    display: flex;
    align-items: center;
    gap: var(--primitive-spacing-8);
  }

  .score__value {
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-base);
    font-variant-numeric: tabular-nums;
  }

  .pickers {
    display: flex;
    gap: var(--primitive-spacing-8);
    flex-wrap: wrap;
  }

  .picker {
    display: flex;
    flex-direction: column;
    gap: var(--primitive-spacing-2);
    flex: 1 1 160px;
    min-width: 0;
  }

  .sample {
    display: flex;
    flex-direction: column;
    gap: var(--primitive-spacing-4);
    padding: var(--primitive-spacing-12);
    border: var(--semantic-geometry-border-width) solid var(--semantic-color-border-default);
    border-radius: var(--primitive-radius-base);
  }

  .sample__title {
    font-size: var(--semantic-font-size-title);
    font-weight: var(--primitive-font-weight-bold);
  }

  .sample__body {
    font-size: var(--semantic-font-size-base);
  }

  .verdict {
    display: flex;
    align-items: center;
    gap: var(--primitive-spacing-6);
    flex-wrap: wrap;
  }

  .verdict__ratio {
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-title);
    font-variant-numeric: tabular-nums;
  }

  .tag-row {
    display: flex;
    align-items: center;
    gap: var(--primitive-spacing-8);
    min-height: 24px;
  }

  .theme-grid {
    display: grid;
    grid-template-columns: 96px 1fr;
    gap: var(--primitive-spacing-6) var(--primitive-spacing-8);
    align-items: center;
    width: 100%;
  }
</style>
