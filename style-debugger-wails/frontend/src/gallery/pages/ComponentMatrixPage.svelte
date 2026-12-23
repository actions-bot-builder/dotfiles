<script lang="ts">
  import {
    BadgeButton,
    Button,
    ButtonGroup,
    CheckBox,
    CodeTextEdit,
    ColorField,
    ColorSwatchButton,
    ConfirmButton,
    DataTable,
    EmptyState,
    EqualizerButton,
    EqualizerPanel,
    ErrorDetailsDialog,
    ErrorToast,
    FeedbackButton,
    FilePreviewPane,
    FilterPillBar,
    FindBar,
    FooterPanel,
    FormField,
    GroupBox,
    HeatmapGrid,
    InlineLabelEdit,
    InsetPanel,
    IssuesDialog,
    MediaCard,
    MediaHeaderPanel,
    MeterBar,
    NumberInput,
    PathInputRow,
    PathListEditor,
    PopoverCard,
    PreviewDialog,
    ResizableTextEdit,
    ScoreBadge,
    SearchBar,
    SearchFilterHeader,
    SelectionPopupBox,
    SettingsDialogBase,
    ShortcutHelpDialog,
    SmallButton,
    SplitPane,
    StandardListView,
    TabBar,
    TagChipEditor,
    TagPopupBox,
    TextInput,
    Tree,
    UiScaleSelector,
    UiSettingsDialog,
    UndoToast,
    WaveformBar,
  } from "commonui-svelte";

  type Props = {
    onStatus?: (message: string, isError?: boolean) => void;
  };

  let { onStatus }: Props = $props();

  type ModalKind = null | "error" | "preview" | "shortcuts" | "settings" | "issues" | "uiScale";
  let activeModal = $state<ModalKind>(null);

  let compactText = $state("Prefilled value");
  let compactSpin = $state(42);
  let compactDecimal = $state(1.25);
  let inlineLabel = $state("Double-click to rename");
  let pathVal = $state("/srv/library");
  let resText = $state("~/Videos\n~/Downloads");
  let findQuery = $state("me");
  let findOpen = $state(true);
  let pillId = $state(0);
  let segId = $state(1);
  let uiScalePct = $state(125);
  let tagCustom = $state(["dynamic-tag"]);
  let tagSuggested = $state(["CORE", "UI"]);
  let pathItems = $state(["/usr/share", "/tmp"]);

  const sampleError = {
    httpStatus: 502,
    endpoint: "/api/v1/library",
    method: "GET",
    errorCode: "bad_gateway",
    message: "The server did not answer in time.",
    rawResponse: JSON.stringify({ code: "bad_gateway", detail: "Upstream timeout" }, null, 2),
  };
</script>

<div class="matrix">
  <div class="cui-caption">
    40+ components · 52 configurations · 9 groups (mirrors C++ ComponentCatalog)
  </div>

  <GroupBox title="Text inputs">
    <div class="matrix__row">
      <div class="matrix__meta">
        <span class="matrix__title">TextInput · empty & prefilled</span>
        <span class="cui-caption">Compact row height with placeholder and prefilled text.</span>
      </div>
      <div class="matrix__control cui-stack">
        <TextInput compact placeholder="Compact single-line text" />
        <TextInput compact bind:value={compactText} clearable />
      </div>
    </div>
    <div class="matrix__row">
      <div class="matrix__meta">
        <span class="matrix__title">NumberInput · integer & decimals</span>
        <span class="cui-caption">Integer field with unit suffix and fractional precision.</span>
      </div>
      <div class="matrix__control cui-cluster">
        <NumberInput compact bind:value={compactSpin} min={0} max={240} suffix=" min" />
        <NumberInput compact bind:value={compactDecimal} min={0} max={2} step={0.05} decimals={2} suffix="×" />
      </div>
    </div>
    <div class="matrix__row">
      <div class="matrix__meta">
        <span class="matrix__title">InlineLabelEdit</span>
        <span class="cui-caption">Label that turns into an input field on double click.</span>
      </div>
      <div class="matrix__control">
        <InlineLabelEdit bind:value={inlineLabel} placeholder="Name" />
      </div>
    </div>
    <div class="matrix__row">
      <div class="matrix__meta">
        <span class="matrix__title">FormField & PathInputRow</span>
        <span class="cui-caption">Label + control + help text stack and folder path input.</span>
      </div>
      <div class="matrix__control cui-stack">
        <FormField label="Display name" hint="Shown in notifications and the window title.">
          <TextInput value="Style Debugger" />
        </FormField>
        <PathInputRow
          bind:path={pathVal}
          placeholder="/absolute/path"
          onBrowse={async () => "/srv/library"}
        />
      </div>
    </div>
    <div class="matrix__row">
      <div class="matrix__meta">
        <span class="matrix__title">ResizableTextEdit · items & fixed</span>
        <span class="cui-caption">Multi-line editor with drag grip and fixed-height variant.</span>
      </div>
      <div class="matrix__control cui-stack">
        <ResizableTextEdit title="Paths" hint="One path per line" bind:value={resText} height={72} />
        <ResizableTextEdit title="Notes" gripVisible={false} placeholder="No grip" height={60} />
      </div>
    </div>
  </GroupBox>

  <GroupBox title="Search bars">
    <div class="matrix__row">
      <div class="matrix__meta">
        <span class="matrix__title">SearchBar · grammar, help & history</span>
        <span class="cui-caption">Prefix pills, help popover trigger, and Ctrl+Space history.</span>
      </div>
      <div class="matrix__control cui-stack">
        <SearchBar placeholder="Search everything…" />
        <SearchBar
          value="content:remux "
          grammarPrefixes={["content:", "tag:", "year:"]}
          helpHtml="<b>Grammar</b><br>content: tag: year:"
          historyEntries={["remux", "tag:4k", "year:1965"]}
        />
      </div>
    </div>
    <div class="matrix__row">
      <div class="matrix__meta">
        <span class="matrix__title">SearchFilterHeader & FilterPillBar</span>
        <span class="cui-caption">Toolbar with filter checkboxes and exclusive count pills.</span>
      </div>
      <div class="matrix__control cui-stack">
        <SearchFilterHeader
          options={[
            { id: "watched", label: "Watched", checked: false },
            { id: "missing", label: "Missing", checked: false },
          ]}
          statusText="128 matches"
        />
        <FilterPillBar
          items={[
            { id: 0, label: "All" },
            { id: 1, label: "Missing", badge: 12 },
            { id: 2, label: "Watched" },
          ]}
          bind:selectedId={pillId}
        />
      </div>
    </div>
    <div class="matrix__row">
      <div class="matrix__meta">
        <span class="matrix__title">FindBar</span>
        <span class="cui-caption">Compact in-editor find bar with match counter.</span>
      </div>
      <div class="matrix__control">
        <FindBar bind:open={findOpen} bind:query={findQuery} matchCount={2} currentMatch={0} />
      </div>
    </div>
  </GroupBox>

  <GroupBox title="Buttons and chips">
    <div class="matrix__row">
      <div class="matrix__meta">
        <span class="matrix__title">ButtonGroup, SmallButton, BadgeButton, ConfirmButton, FeedbackButton</span>
        <span class="cui-caption">Connected segments and stateful compact action buttons.</span>
      </div>
      <div class="matrix__control cui-cluster">
        <ButtonGroup
          items={[
            { id: 0, label: "Day" },
            { id: 1, label: "Week" },
            { id: 2, label: "Month" },
          ]}
          bind:selectedId={segId}
        />
        <SmallButton>Small</SmallButton>
        <BadgeButton changesPending>Changes</BadgeButton>
        <ConfirmButton text="Delete" confirmText="Really delete?" />
        <FeedbackButton text="Copy" feedbackText="Copied!" />
      </div>
    </div>
    <div class="matrix__row">
      <div class="matrix__meta">
        <span class="matrix__title">ColorSwatchButton, ColorField & ScoreBadge</span>
        <span class="cui-caption">Color pickers and rating ramp pills.</span>
      </div>
      <div class="matrix__control cui-cluster">
        <ColorSwatchButton color="#6a9ed8" showColorText />
        <div style="width: 240px"><ColorField color="#d89e6a" /></div>
        <ScoreBadge score={2.0} />
        <ScoreBadge score={6.5} />
        <ScoreBadge score={9.5} />
      </div>
    </div>
    <div class="matrix__row">
      <div class="matrix__meta">
        <span class="matrix__title">TagChipEditor · suggestions, custom & read-only</span>
        <span class="cui-caption">Editable suggestion chips, free-form input, and locked mode.</span>
      </div>
      <div class="matrix__control cui-stack">
        <TagChipEditor bind:tags={tagSuggested} suggestions={["CORE", "UI", "DESKTOP"]} />
        <TagChipEditor bind:tags={tagCustom} allowCustomTags />
        <TagChipEditor tags={["LOCKED", "STATIC"]} editable={false} />
      </div>
    </div>
  </GroupBox>

  <GroupBox title="Panels and popovers">
    <div class="matrix__row">
      <div class="matrix__meta">
        <span class="matrix__title">FooterPanel & InsetPanel</span>
        <span class="cui-caption">Compact surface containers with themed dividers.</span>
      </div>
      <div class="matrix__control cui-stack">
        <FooterPanel>
          {#snippet left()}<span class="cui-caption">3 peers</span><span class="cui-divider-v"></span><span class="cui-caption">Connected</span>{/snippet}
          {#snippet right()}<span class="cui-caption">Updated just now</span>{/snippet}
        </FooterPanel>
        <InsetPanel>
          <span class="cui-caption">3 peers</span>
          <span class="cui-divider-v"></span>
          <span class="cui-caption">Connect</span>
        </InsetPanel>
      </div>
    </div>
    <div class="matrix__row">
      <div class="matrix__meta">
        <span class="matrix__title">PopoverCard, EmptyState, UndoToast & ErrorToast</span>
        <span class="cui-caption">Floating surfaces, empty placeholder, and action toasts.</span>
      </div>
      <div class="matrix__control cui-stack">
        <PopoverCard><div style="padding: 8px">Hover details card</div></PopoverCard>
        <EmptyState
          title="Nothing here yet"
          message="Add a folder to start indexing."
          actionLabel="Add folder"
          onAction={() => onStatus?.("EmptyState action")}
        />
        <UndoToast title="3 files removed" />
        <ErrorToast error={sampleError} onclick={() => (activeModal = "error")} />
      </div>
    </div>
    <div class="matrix__row">
      <div class="matrix__meta">
        <span class="matrix__title">SelectionPopupBox & TagPopupBox</span>
        <span class="cui-caption">Searchable multi-select and tag filter popups.</span>
      </div>
      <div class="matrix__control cui-cluster">
        <SelectionPopupBox items={["Alpha", "Beta", "Gamma"]} selected={["Beta"]} showClearOption />
        <TagPopupBox availableTags={["CORE", "UI", "DESKTOP"]} selectedTags={["UI"]} />
      </div>
    </div>
  </GroupBox>

  <GroupBox title="Lists, tables and tabs">
    <div class="matrix__row">
      <div class="matrix__meta">
        <span class="matrix__title">DataTable & Tree</span>
        <span class="cui-caption">Table with dividers and hierarchical checkable tree.</span>
      </div>
      <div class="matrix__control matrix__pair">
        <DataTable
          rows={[
            { id: "1", name: "Row 1", kind: "video", size: "1.2 GiB" },
            { id: "2", name: "Row 2", kind: "audio", size: "420 MiB" },
            { id: "3", name: "Row 3", kind: "video", size: "2.4 GiB" },
          ]}
          columns={[
            { key: "name", header: "Name" },
            { key: "kind", header: "Kind" },
            { key: "size", header: "Size", align: "end" },
          ]}
          dividerAfterRows={[1]}
          height="140px"
        />
        <div style="height: 140px">
          <Tree
            checkable
            expandedIds={["root"]}
            nodes={[
              {
                id: "root",
                name: "Media",
                isDir: true,
                children: [
                  { id: "ep1", name: "episode-01.mkv", checkable: true, checked: true },
                  { id: "notes", name: "notes.txt", checkable: true, checked: false },
                ],
              },
            ]}
          />
        </div>
      </div>
    </div>
    <div class="matrix__row">
      <div class="matrix__meta">
        <span class="matrix__title">SplitPane, PathListEditor, StandardListView & TabBar</span>
        <span class="cui-caption">Grip splitters, path list editor, list delegate, and close/add tabs.</span>
      </div>
      <div class="matrix__control cui-stack">
        <div style="height: 64px">
          <SplitPane defaultSize={45}>
            {#snippet first()}<div class="cui-panel" style="padding: 8px; height: 100%">Left pane</div>{/snippet}
            {#snippet second()}<div class="cui-panel" style="padding: 8px; height: 100%">Right pane</div>{/snippet}
          </SplitPane>
        </div>
        <PathListEditor
          title="Watch folders"
          bind:paths={pathItems}
          viewHeight={64}
          onBrowse={async () => "/opt/media"}
        />
        <div style="height: 96px">
          <StandardListView
            items={[
              { id: "a", title: "Alpha", subtitle: "Item 1" },
              { id: "b", title: "Beta", subtitle: "Item 2" },
            ]}
          />
        </div>
        <div style="height: 96px">
          <TabBar
            tabs={[
              { value: "t1", label: "Tab 1" },
              { value: "t2", label: "Tab 2" },
            ]}
            closeButtonsVisible
            addTabButtonVisible
          >
            {#snippet panel(id)}<div style="padding: 8px">Page {id}</div>{/snippet}
          </TabBar>
        </div>
      </div>
    </div>
  </GroupBox>

  <GroupBox title="Cards, media and values">
    <div class="matrix__row">
      <div class="matrix__meta">
        <span class="matrix__title">EqualizerButton, MediaCard & MediaHeaderPanel</span>
        <span class="cui-caption">Header badge button, poster card, and beside/above layouts.</span>
      </div>
      <div class="matrix__control cui-cluster">
        <EqualizerButton active />
        <MediaCard posterWidth={110} posterHeight={140} scorePercent={87}>
          <span class="cui-caption">Movie title</span>
        </MediaCard>
        <div style="width: 280px">
          <MediaHeaderPanel
            layout="beside"
            posterWidth={96}
            posterHeight={132}
            scorePercent={90}
            synopsis="A long synopsis that wraps beside the poster."
          />
        </div>
      </div>
    </div>
    <div class="matrix__row">
      <div class="matrix__meta">
        <span class="matrix__title">EqualizerPanel, WaveformBar, MeterBar, HeatmapGrid & FilePreviewPane</span>
        <span class="cui-caption">10-band EQ curve, audio waveform, meters, heatmap, and file preview.</span>
      </div>
      <div class="matrix__control cui-stack">
        <EqualizerPanel />
        <WaveformBar />
        <MeterBar caption="Disk usage" value={0.68} />
        <MeterBar caption="Scanning…" indeterminate />
        <HeatmapGrid
          rowHeaders={["Mon", "Tue"]}
          colHeaders={["AM", "PM"]}
          cells={[
            { row: 0, col: 0, value: 1 },
            { row: 0, col: 1, value: 4 },
            { row: 1, col: 0, value: 2 },
            { row: 1, col: 1, value: 8 },
          ]}
          markedCoord={{ row: 1, col: 1 }}
        />
        <div style="height: 140px">
          <FilePreviewPane mode="text" title="notes.txt" text="sample\n" />
        </div>
      </div>
    </div>
  </GroupBox>

  <GroupBox title="Application chrome, Editors & Dialogs">
    <div class="matrix__row">
      <div class="matrix__meta">
        <span class="matrix__title">UiScaleSelector & CodeTextEdit</span>
        <span class="cui-caption">UI scale stepper and line-numbered code editor.</span>
      </div>
      <div class="matrix__control cui-stack">
        <div style="width: 140px"><UiScaleSelector bind:percent={uiScalePct} /></div>
        <div style="height: 110px">
          <CodeTextEdit value={"int main() {\n  return 0;\n}"} />
        </div>
      </div>
    </div>
    <div class="matrix__row">
      <div class="matrix__meta">
        <span class="matrix__title">Modal Dialogs</span>
        <span class="cui-caption">Lazy-mounted on click to avoid idle DOM/memory overhead.</span>
      </div>
      <div class="matrix__control cui-cluster">
        <Button compact onclick={() => (activeModal = "error")}>ErrorDetailsDialog</Button>
        <Button compact onclick={() => (activeModal = "preview")}>PreviewDialog</Button>
        <Button compact onclick={() => (activeModal = "shortcuts")}>ShortcutHelpDialog</Button>
        <Button compact onclick={() => (activeModal = "settings")}>SettingsDialogBase</Button>
        <Button compact onclick={() => (activeModal = "issues")}>IssuesDialog</Button>
        <Button compact onclick={() => (activeModal = "uiScale")}>UiSettingsDialog</Button>
      </div>
    </div>
  </GroupBox>
</div>

{#if activeModal === "error"}
  <ErrorDetailsDialog open={true} error={sampleError} />
{:else if activeModal === "preview"}
  <PreviewDialog open={true} title="Preview" />
{:else if activeModal === "shortcuts"}
  <ShortcutHelpDialog
    open={true}
    title="Shortcuts"
    entries={[
      { keys: "Ctrl+F", description: "Focus search" },
      { keys: "Ctrl+S", description: "Save" },
    ]}
  />
{:else if activeModal === "settings"}
  <SettingsDialogBase
    open={true}
    title="Settings"
    tabs={[{ value: "general", label: "General" }]}
  >
    {#snippet tabContent()}
      <FormField label="Library"><TextInput value="Library" /></FormField>
      <CheckBox checked label="Scan on startup" />
    {/snippet}
  </SettingsDialogBase>
{:else if activeModal === "issues"}
  <IssuesDialog
    open={true}
    issues={[
      {
        key: "thumb",
        severity: "warning",
        summary: "Thumbnail missing",
        detail: "episode-01.mkv",
        count: 1,
        lastSeen: "2025-11-19",
      },
    ]}
  />
{:else if activeModal === "uiScale"}
  <UiSettingsDialog open={true} bind:percent={uiScalePct} />
{/if}

<style>
  .matrix {
    display: flex;
    flex-direction: column;
    gap: var(--primitive-spacing-12);
    padding: var(--primitive-spacing-12);
  }

  .matrix__row {
    display: flex;
    align-items: flex-start;
    gap: var(--primitive-spacing-12);
    padding-block: var(--primitive-spacing-4);
    border-bottom: 1px solid var(--semantic-color-border-subtle);
  }

  .matrix__row:last-child {
    border-bottom: none;
  }

  .matrix__meta {
    display: flex;
    flex-direction: column;
    gap: 2px;
    width: 260px;
    flex-shrink: 0;
  }

  .matrix__title {
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-base);
    font-weight: var(--primitive-font-weight-bold);
  }

  .matrix__control {
    flex: 1 1 auto;
    min-width: 0;
  }

  .matrix__pair {
    display: grid;
    grid-template-columns: repeat(auto-fit, minmax(220px, 1fr));
    gap: var(--primitive-spacing-8);
  }
</style>
