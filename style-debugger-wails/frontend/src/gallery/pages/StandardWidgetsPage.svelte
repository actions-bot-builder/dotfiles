<script lang="ts">
  import { bridge } from "../../platform/bridge";
  import {
    Badge,
    BadgeButton,
    Button,
    ButtonGroup,
    CalendarWidget,
    CheckBox,
    ComboBox,
    CommandLinkButton,
    Dial,
    GroupBox,
    KeySequenceEdit,
    LcdNumber,
    NumberInput,
    ProgressBar,
    RadioGroup,
    Slider,
    SmallButton,
    TextInput,
  } from "commonui-svelte";

  let lastAction = $state("");
  let checked = $state(true);
  let partial = $state(true);
  let radio = $state("a");
  let selection = $state("one");
  let entryValue = $state("Editable Combo Entry A");
  let segmentId = $state(1);
  let clearable = $state("Editable text with clear button");
  let slider = $state(0.65);
  let dialValue = $state(65);
  let vertical = $state(0.8);
  let dollar = $state(42);
  let percent = $state(75.5);
  let count = $state(10);
  let groupEnabled = $state(true);
  let font = $state("atkinson");
  let date = $state("19 11 2025");
  let time = $state("15:41");
  let selectedDay = $state(19);
  let shortcut = $state("Ctrl+Shift+X");

  const segmentItems = [
    { id: 0, label: "Day" },
    { id: 1, label: "Week" },
    { id: 2, label: "Month" },
    { id: 3, label: "Year" },
  ];
  const fonts = [
    { value: "atkinson", label: "Atkinson Hyperlegible Next" },
    { value: "mono", label: "Adwaita Mono" },
  ];
  const options = [
    { value: "one", label: "Selection Option 1" },
    { value: "two", label: "Selection Option 2" },
    { value: "three", label: "Selection Option 3" },
  ];
  const entries = [
    { value: "Editable Combo Entry A", label: "Editable Combo Entry A" },
    { value: "Editable Combo Entry B", label: "Editable Combo Entry B" },
  ];
</script>

<div class="standard">
  <GroupBox title="QPushButton & SmallButton Variants">
    <Button
      onclick={() => (lastAction = "Standard button clicked")}>Standard QPushButton</Button
    >
    <Button variant="success" onclick={() => (lastAction = "Accent button clicked")}>
      Accent Primary Action
    </Button>
    <Button variant="danger">Warning / Remove Action</Button>
    <Button checkable checked>Checkable Button (Toggle On)</Button>
    <Button disabled>Disabled QPushButton</Button>

    <div class="cui-cluster">
      <SmallButton>SmallButton</SmallButton>
      <SmallButton>Save</SmallButton>
      <SmallButton disabled>Disabled</SmallButton>
      <BadgeButton changesPending>Changed</BadgeButton>
    </div>
    <div class="cui-cluster">
      <SmallButton>ToolButton</SmallButton>
      <SmallButton variant="flat">AutoRaise</SmallButton>
      <SmallButton hasMenu>Menu Action</SmallButton>
    </div>

    <span class="cui-caption">Segmented QButtonGroup Selection:</span>
    <ButtonGroup items={segmentItems} bind:selectedId={segmentId} compact={false} />
    {#if lastAction}
      <span class="cui-caption" aria-live="polite">{lastAction}</span>
    {/if}
  </GroupBox>

  <GroupBox title="QCheckBox & QRadioButton Controls">
    <CheckBox label="Unchecked QCheckBox" />
    <CheckBox label="Checked QCheckBox" checked />
    <CheckBox label="Tristate (Partially Checked)" bind:checked bind:indeterminate={partial} />
    <CheckBox label="Disabled Checked" checked disabled />
    <CheckBox label="Disabled Unchecked" disabled />

    <RadioGroup
      label="Radio options"
      bind:value={radio}
      options={[
        { value: "a", label: "Radio Option A (Active)" },
        { value: "b", label: "Radio Option B" },
        { value: "c", label: "Radio Option C (Disabled)", disabled: true },
      ]}
    />
  </GroupBox>

  <GroupBox title="QLineEdit & QComboBox Validation States">
    <TextInput placeholder="Standard QLineEdit with placeholder…" />
    <TextInput bind:value={clearable} clearable />
    <div class="cui-cluster path-row">
      <TextInput value="~/Projects/my-app" />
      <Button
        compact
        onclick={async () => {
          const chosen = await bridge.chooseDirectory("Select Directory");
          lastAction = chosen ? `Selected ${chosen}` : "Browse cancelled";
        }}
      >
        Browse
      </Button>
    </div>
    <TextInput value="Valid input: /home/user/Documents" validation="valid" />
    <TextInput value="Error: Invalid directory path not found" validation="error" />
    <TextInput type="password" value="Example password" label="Password" />
    <TextInput value="Disabled Line Edit" disabled />
    <ComboBox bind:value={selection} options={options} label="Selection" />
    <ComboBox bind:value={entryValue} options={entries} editable label="Combo entry" />
  </GroupBox>

  <GroupBox title="Numeric, Sliders, Dials & Progress">
    <div class="spins">
      <NumberInput bind:value={dollar} min={0} max={1000} prefix="$ " compact label="Dollar" />
      <NumberInput
        bind:value={percent}
        min={0}
        max={100}
        step={0.5}
        decimals={2}
        suffix=" %"
        compact
        label="Percent"
      />
      <NumberInput bind:value={count} min={0} max={100} compact disabled label="Count" />
    </div>

    <div class="cui-cluster">
      <div class="cui-grow">
        <Slider
          bind:value={slider}
          label="Slider"
          onValueChange={(next) => (dialValue = Math.round(next * 100))}
        />
      </div>
      <Dial bind:value={dialValue} onchange={(next) => (slider = next / 100)} />
      <LcdNumber value={Math.round(slider * 100)} />
    </div>

    <div class="cui-cluster">
      <div class="vertical"><Slider bind:value={vertical} vertical label="Vertical slider" /></div>
      <div class="progress-vertical">
        <ProgressBar value={vertical} vertical label="Vertical progress" />
      </div>
      <div class="progress-column">
        <ProgressBar value={slider} label="Slider progress" />
        <ProgressBar indeterminate label="Indeterminate progress" />
      </div>
    </div>
  </GroupBox>

  <GroupBox title="QDateTimeEdit & Calendar">
    <TextInput value={`${date} ${time}`} label="Date" />
    <div class="cui-cluster">
      <TextInput bind:value={date} class="cui-grow" label="Date field" />
      <TextInput bind:value={time} class="cui-grow" label="Time field" />
    </div>

    <CalendarWidget
      year={2025}
      month={11}
      bind:day={selectedDay}
      onSelect={(d) => (date = `${String(d.day).padStart(2, "0")} ${String(d.month).padStart(2, "0")} ${d.year}`)}
    />
  </GroupBox>

  <GroupBox title="Typography, Badges & Checkable Groups">
    <span class="cui-heading">Heading 1 — 15px Bold Accent</span>
    <span class="cui-section-title">Section Heading — 12px DemiBold</span>
    <span class="cui-body">Standard Body Text (@text on @window)</span>
    <span class="cui-muted">Muted descriptive text (@muted)</span>
    <div class="cui-cluster">
      <Badge text="SUCCESS" variant="success" />
      <Badge text="WARNING" variant="warning" />
      <Badge text="ERROR" variant="danger" />
    </div>

    <GroupBox title="Checkable Group Container" checkable bind:checked={groupEnabled}>
      <TextInput value="Controlled by groupbox checkbox" disabled={!groupEnabled} />
    </GroupBox>
  </GroupBox>

  <GroupBox title="Advanced Inputs & Buttons">
    <CommandLinkButton
      title="Command Link Button"
      description="Action description text below title"
      onclick={() => (lastAction = "Command link clicked")}
    />
    <ComboBox bind:value={font} options={fonts} label="Preview font" />
    <KeySequenceEdit bind:value={shortcut} />
    <div class="actions">
      <Button compact onclick={() => (lastAction = "OK")}>OK</Button>
      <Button compact onclick={() => (lastAction = "Cancel")}>Cancel</Button>
      <Button compact onclick={() => (lastAction = "Apply")}>Apply</Button>
    </div>
  </GroupBox>

  <GroupBox title="Text Display & Browsers">
    <div class="browser">
      <strong>Rich text is supported in QTextBrowser.</strong>
      <a href="https://v3.wails.io/" target="_blank" rel="noreferrer">Clickable external links</a>
      <span>• List item 1</span>
      <span>• List item 2</span>
    </div>
  </GroupBox>
</div>

<style>
  /* QGridLayout gives the three gallery columns equal 384px cells and every
     box in a row stretches to the row's tallest content. */
  .standard {
    display: grid;
    grid-template-columns: repeat(3, minmax(0, 1fr));
    gap: var(--primitive-spacing-12);
    align-items: stretch;
    padding: var(--primitive-spacing-12);
  }

  .standard :global(.cui-groupbox) {
    height: 100%;
    min-width: 0;
    /* QGridLayout's 6px cell inset plus the group's own 21px top inset put the
       first control at 39px; its fields keep QLineEdit's 33px pitch. */
    padding-top: 27px;
    padding-bottom: 10px;
  }

  .standard :global(.cui-groupbox__content) {
    gap: calc(var(--primitive-spacing-8) - 1px);
  }

  /* The command link is the one expanding row in its group in the reference. */
  .standard :global(.cui-cmd-link) {
    min-height: 90px;
    /* Qt insets the command link 3px below the group's content top. */
    margin-top: 2px;
  }

  .actions {
    display: flex;
    justify-content: flex-end;
    gap: var(--primitive-spacing-6);
    /* QDialogButtonBox keeps a 3px bottom margin inside the group. */
    margin-bottom: 3px;
  }

  /* The field's own 100% width would claim the row and clip the Browse label. */
  .path-row > :global(.cui-input) {
    flex: 1 1 0;
    min-width: 0;
  }

  .spins {
    display: flex;
    gap: var(--primitive-spacing-4);
  }

  .spins > :global(*) {
    flex: 1 1 0;
    min-width: 0;
  }

  .vertical {
    height: var(--component-slider-vertical-length);
    display: flex;
    align-items: stretch;
  }

  .progress-vertical {
    height: var(--component-slider-vertical-length);
    display: flex;
    align-items: stretch;
  }

  .progress-vertical > :global(.cui-progress) {
    height: 100%;
  }

  .progress-column {
    display: flex;
    flex-direction: column;
    gap: var(--primitive-spacing-6);
    flex: 1 1 auto;
    min-width: 0;
  }

  .browser {
    display: flex;
    flex-direction: column;
    gap: var(--primitive-spacing-6);
    padding: var(--primitive-spacing-12);
    border: var(--semantic-geometry-border-width) solid var(--semantic-color-border-subtle);
    border-radius: var(--primitive-radius-base);
    background: var(--semantic-color-surface-default);
  }

  .browser a {
    color: var(--semantic-color-accent-primary);
  }
</style>
