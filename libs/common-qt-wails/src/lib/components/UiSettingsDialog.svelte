<script lang="ts">
  import SettingsDialogBase from "./SettingsDialogBase.svelte";
  import FormField from "./FormField.svelte";
  import UiScaleSelector from "./UiScaleSelector.svelte";

  type Props = {
    open?: boolean;
    title?: string;
    percent?: number;
    onSave?: (percent: number) => Promise<boolean> | boolean;
  };

  let {
    open = $bindable(false),
    title = "Interface",
    percent = $bindable(100),
    onSave,
  }: Props = $props();
</script>

<SettingsDialogBase
  bind:open
  {title}
  tabs={[{ value: "ui", label: "UI" }]}
  onSave={() => (onSave ? onSave(percent) : true)}
>
  {#snippet tabContent()}
    <FormField
      label="UI Scale:"
      hint="Applies the next time the application starts."
    >
      <UiScaleSelector bind:percent />
    </FormField>
  {/snippet}
</SettingsDialogBase>
