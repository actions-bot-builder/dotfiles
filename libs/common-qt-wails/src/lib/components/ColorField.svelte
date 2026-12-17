<script lang="ts">
  import TextInput from "./TextInput.svelte";
  import SmallButton from "./SmallButton.svelte";
  import ColorSwatchButton from "./ColorSwatchButton.svelte";
  import { parseHexColor } from "../utilities/color";

  type Props = {
    color?: string;
    placeholder?: string;
    pickerTitle?: string;
    showAlpha?: boolean;
    onColorChanged?: (color: string) => void;
    class?: string;
  };

  let {
    color = $bindable(""),
    placeholder = "Hex colour, e.g. #09F7D0",
    pickerTitle = "Pick a colour",
    showAlpha = false,
    onColorChanged,
    class: className = "",
  }: Props = $props();

  let text = $state(color);

  $effect(() => {
    if (color && parseHexColor(text) !== parseHexColor(color)) {
      text = color;
    }
  });

  function handleTextInput(raw: string) {
    text = raw;
    const parsed = parseHexColor(raw);
    if (parsed) {
      color = parsed;
      onColorChanged?.(parsed);
    } else if (!raw.trim()) {
      color = "";
      onColorChanged?.("");
    }
  }
</script>

<div class="cui-color-field {className}" data-cui-component="ColorField">
  <TextInput
    value={text}
    {placeholder}
    oninput={(e) => handleTextInput(e.currentTarget.value)}
  />
  <ColorSwatchButton
    bind:color
    {pickerTitle}
    {showAlpha}
    class="cui-color-field-swatch"
    onColorChanged={(next) => {
      text = next;
      onColorChanged?.(next);
    }}
  />
  <SmallButton
    onclick={() => {
      text = "";
      color = "";
      onColorChanged?.("");
    }}
  >
    Clear
  </SmallButton>
</div>

<style>
  .cui-color-field {
    display: flex;
    align-items: center;
    gap: 6px;
    width: 100%;
  }

  /* The field's own 100% width would claim the whole row and clip the swatch
     and Clear button; in this row it takes the remaining space instead. */
  .cui-color-field > :global(.cui-input) {
    flex: 1 1 0;
    min-width: 0;
  }

  :global(.cui-color-field-swatch) {
    width: 26px !important;
    min-width: 26px !important;
    height: 26px !important;
    padding: 0 !important;
  }
</style>
