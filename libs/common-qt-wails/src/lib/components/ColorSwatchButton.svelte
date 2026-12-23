<script lang="ts">
  import Button from "./Button.svelte";
  import ColorPickerDialog from "./ColorPickerDialog.svelte";
  import { contrastTextColor, toHexString } from "../utilities/color";
  import { themeColor, themeStore } from "../utilities/theme.svelte";

  type Props = {
    color?: string;
    label?: string;
    pickerTitle?: string;
    showColorText?: boolean;
    showAlpha?: boolean;
    onColorChanged?: (color: string) => void;
    class?: string;
  };

  let {
    color = $bindable(""),
    label = "",
    pickerTitle = "Pick colour",
    showColorText = false,
    showAlpha = false,
    onColorChanged,
    class: className = "",
  }: Props = $props();

  let open = $state(false);
  let isValid = $derived(Boolean(color && color.trim() !== ""));

  let colors = $derived.by(() => {
    void themeStore.config;
    if (!isValid) return { fill: undefined, border: undefined, ink: undefined };
    return {
      fill: color,
      border: themeColor("Border"),
      ink: contrastTextColor(color, themeColor("PrimaryText"), themeColor("TextOnAccent")),
    };
  });

  let displayText = $derived(isValid ? (showColorText ? toHexString(color) : label) : label);
</script>

<Button
  variant={isValid ? "default" : "colorPickerEmpty"}
  instanceFill={colors.fill}
  instanceBorder={colors.border}
  instanceInk={colors.ink}
  class={className}
  onclick={() => (open = true)}
>
  {displayText}
</Button>

{#if open}
  <ColorPickerDialog
    bind:open
    title={pickerTitle}
    initialColor={color || "#ffffff"}
    {showAlpha}
    onPick={(chosen) => {
      color = chosen;
      onColorChanged?.(chosen);
    }}
  />
{/if}
