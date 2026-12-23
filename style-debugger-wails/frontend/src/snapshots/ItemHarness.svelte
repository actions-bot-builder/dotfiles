<script lang="ts">
  import {
    BadgeButton,
    Button,
    CheckBox,
    ComboBox,
    ErrorToast,
    FooterPanel,
    GroupBox,
    MeterBar,
    NumberInput,
    RadioGroup,
    ScoreBadge,
    Slider,
    SmallButton,
    TabBar,
    TagBadge,
    TextInput,
    type ApiErrorInfo,
  } from "commonui-svelte";

  // One control per canvas, at the exact size `items.txt` publishes. The
  // gallery pages place controls in layouts; this page deliberately does not,
  // so the comparison sees the painter and not the layout.
  let { item, width, height }: { item: string; width: number; height: number } = $props();

  const group = $derived(item.split("/")[0]);
  const mode = $derived(item.split("/")[1] ?? "");

  const toastError: ApiErrorInfo = {
    httpStatus: 503,
    endpoint: "/api/items",
    method: "GET",
    errorCode: "unavailable",
    message: "The service is not responding.",
    rawResponse: "",
  };

  let scrollEl = $state<HTMLDivElement | null>(null);

  // Qt's scroll bar sits at value 30 of a 0..100 range; scrolling the browser's
  // own bar to the same fraction puts its handle where the reference has it.
  $effect(() => {
    if (scrollEl) {
      scrollEl.scrollTop = 72;
    }
  });
</script>

<div
  class="snapshot-canvas"
  data-item={item}
  data-snapshot-ready="true"
  style:width="{width}px"
  style:height="{height}px"
>
  {#if group === "button"}
    {#if mode === "default"}
      <Button>Default</Button>
    {:else if mode === "primary"}
      <Button variant="primary">Primary</Button>
    {:else if mode === "accent"}
      <Button variant="accent">Accent</Button>
    {:else if mode === "success"}
      <Button variant="success">Success</Button>
    {:else if mode === "danger"}
      <Button variant="danger">Danger</Button>
    {:else if mode === "muted"}
      <Button variant="muted">Muted</Button>
    {:else if mode === "flat"}
      <Button variant="flat">Flat</Button>
    {:else if mode === "checked"}
      <Button checkable checked={true}>Pinned</Button>
    {:else if mode === "disabled"}
      <Button disabled>Disabled</Button>
    {:else if mode === "compact"}
      <SmallButton>Compact</SmallButton>
    {:else if mode === "changed"}
      <BadgeButton changesPending>Changed</BadgeButton>
    {:else}
      <span class="snapshot-unknown">unknown item {item}</span>
    {/if}
  {:else if group === "text-field"}
    {#if mode === "filled"}
      <TextInput value="A fresh episode" label="Text field" />
    {:else if mode === "placeholder"}
      <TextInput placeholder="Search titles…" label="Text field" />
    {:else if mode === "error"}
      <TextInput value="not a path" validation="error" label="Text field" />
    {:else if mode === "disabled"}
      <TextInput value="Disabled" disabled label="Text field" />
    {:else if mode === "compact"}
      <TextInput value="compact" compact label="Text field" />
    {:else}
      <span class="snapshot-unknown">unknown item {item}</span>
    {/if}
  {:else if group === "checkbox"}
    {#if mode === "unchecked"}
      <CheckBox label="Unchecked" />
    {:else if mode === "checked"}
      <CheckBox label="Checked" checked={true} />
    {:else if mode === "partial"}
      <CheckBox label="Partial" indeterminate={true} />
    {:else if mode === "disabled"}
      <CheckBox label="Disabled" checked={true} disabled />
    {:else}
      <span class="snapshot-unknown">unknown item {item}</span>
    {/if}
  {:else if group === "radio"}
    {#if mode === "unchecked"}
      <RadioGroup options={[{ value: "a", label: "Option A" }]} label="Radio" />
    {:else if mode === "checked"}
      <RadioGroup options={[{ value: "b", label: "Option B" }]} value="b" label="Radio" />
    {:else}
      <span class="snapshot-unknown">unknown item {item}</span>
    {/if}
  {:else if group === "combo"}
    {#if mode === "rest"}
      <ComboBox options={["All shows", "Still airing"]} value="Still airing" label="Combo" />
    {:else if mode === "disabled"}
      <ComboBox options={["Disabled"]} value="Disabled" disabled label="Combo" />
    {:else}
      <span class="snapshot-unknown">unknown item {item}</span>
    {/if}
  {:else if group === "spin-box"}
    <NumberInput value={42} min={0} max={100} label="Spin box" />
  {:else if group === "slider"}
    <Slider value={40} min={0} max={100} label="Slider" />
  {:else if group === "meter"}
    <MeterBar value={68} min={0} max={100} label="Meter" />
  {:else if group === "score-badge"}
    <ScoreBadge score={8.7} label="8.7" />
  {:else if group === "badge"}
    <TagBadge tag="comfort" />
  {:else if group === "toast"}
    <ErrorToast error={toastError} />
  {:else if group === "footer"}
    <FooterPanel>
      {#snippet left()}
        <span class="snapshot-footer-label">Media</span>
        <span class="cui-divider-v"></span>
      {/snippet}
      {#snippet right()}
        <SmallButton variant="flat">Review</SmallButton>
      {/snippet}
    </FooterPanel>
  {:else if group === "tab-bar"}
    <TabBar
      tabs={[
        { value: "details", label: "Details" },
        { value: "episodes", label: "Episodes" },
        { value: "availability", label: "Availability" },
      ]}
      value="episodes"
    />
  {:else if group === "group-box"}
    <GroupBox title="Group">
      <TextInput value="Inside a group" label="Inside a group" />
    </GroupBox>
  {:else if group === "scrollbar"}
    <div class="snapshot-scroll" style:width="{width}px" style:height="{height}px" bind:this={scrollEl}>
      <div style="height: 400px"></div>
    </div>
  {:else}
    <span class="snapshot-unknown">unknown item {item}</span>
  {/if}
</div>
