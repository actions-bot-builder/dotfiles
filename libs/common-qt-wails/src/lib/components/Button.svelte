<script lang="ts">
  import type { HTMLButtonAttributes } from "svelte/elements";
  import type { Snippet } from "svelte";
  import { contrastTextColor, pressedShade, tintedSurface } from "../utilities/color";
  import { themeColor, themeStore } from "../utilities/theme.svelte";

  export type ButtonVariant =
    | "default"
    | "primary"
    | "accent"
    | "success"
    | "warning"
    | "danger"
    | "muted"
    | "flat"
    | "compact"
    | "gold"
    | "darkGreen"
    | "purple"
    | "blue"
    | "pill"
    | "colorPickerEmpty"
    | "dashedAdd"
    | "panelButton"
    | "error";

  type Props = Omit<HTMLButtonAttributes, "checked"> & {
    variant?: ButtonVariant;
    compact?: boolean;
    small?: boolean;
    checkable?: boolean;
    checked?: boolean;
    changePending?: boolean;
    changesPending?: boolean;
    segment?: "none" | "first" | "middle" | "last";
    segmentToggleColor?: string;
    instanceFill?: string;
    instanceBorder?: string;
    instanceInk?: string;
    textAlign?: "center" | "left";
    hasMenu?: boolean;
    children?: Snippet;
  };

  let {
    variant = "default",
    compact = false,
    small = false,
    checkable = false,
    checked = $bindable(false),
    changePending = false,
    changesPending = false,
    segment = "none",
    segmentToggleColor,
    instanceFill,
    instanceBorder,
    instanceInk,
    textAlign = "center",
    hasMenu = false,
    disabled = false,
    class: className = "",
    children,
    type = "button",
    onclick,
    ...rest
  }: Props = $props();

  let isCompact = $derived(compact || small || variant === "compact");
  let isPending = $derived(changePending || changesPending);

  const surface = $derived.by(() => {
    const _cfg = themeStore.config;
    void _cfg;

    const textPrimary = themeColor("PrimaryText");
    const textOnAccent = themeColor("TextOnAccent");
    const windowBg = themeColor("WindowBackground");

    let restFill = themeColor("ButtonSurface");
    let hoverFill = isCompact ? themeColor("FocusedSurface") : themeColor("SelectionHover");
    let border = "transparent";
    let ink = textPrimary;
    let dashed = false;
    let transparent = false;
    let pill = variant === "pill";

    switch (variant) {
      case "primary":
        restFill = themeColor("Accent");
        hoverFill = themeColor("AccentHover");
        ink = contrastTextColor(restFill, textPrimary, textOnAccent);
        break;
      case "accent":
        restFill = themeColor("FocusedSurface");
        hoverFill = themeColor("Selection");
        break;
      case "success":
      case "darkGreen":
        restFill = themeColor("Success");
        hoverFill = themeColor("SuccessText");
        ink = contrastTextColor(restFill, textPrimary, textOnAccent);
        break;
      case "warning":
      case "gold":
        restFill = themeColor("Warning");
        hoverFill = themeColor("WarningText");
        border = themeColor("WarningBorder");
        ink = contrastTextColor(restFill, textPrimary, textOnAccent);
        break;
      case "danger":
        restFill = themeColor("Error");
        hoverFill = themeColor("ErrorText");
        ink = contrastTextColor(restFill, textPrimary, textOnAccent);
        break;
      case "error":
        restFill = tintedSurface(themeColor("Error"), 0.22, windowBg);
        hoverFill = tintedSurface(themeColor("Error"), 0.34, windowBg);
        border = themeColor("ErrorText");
        ink = themeColor("ErrorText");
        break;
      case "muted":
        restFill = themeColor("RaisedSurface");
        hoverFill = themeColor("InactiveSelection");
        ink = themeColor("SecondaryText");
        break;
      case "panelButton":
        restFill = themeColor("Surface");
        hoverFill = themeColor("ElevatedSurface");
        ink = themeColor("SecondaryText");
        break;
      case "purple":
        restFill = themeColor("VioletDeep");
        hoverFill = themeColor("Violet");
        break;
      case "blue":
        restFill = themeColor("Selection");
        hoverFill = themeColor("SelectionHover");
        break;
      case "pill":
        restFill = themeColor("RaisedSurface");
        hoverFill = themeColor("Selection");
        ink = themeColor("AccentText");
        break;
      case "colorPickerEmpty":
        restFill = themeColor("FocusedSurface");
        hoverFill = themeColor("Selection");
        border = themeColor("Border");
        ink = themeColor("SecondaryText");
        dashed = true;
        break;
      case "dashedAdd":
        restFill = themeColor("RaisedSurface");
        hoverFill = themeColor("FocusedSurface");
        ink = themeColor("AccentText");
        break;
      case "flat":
        restFill = "transparent";
        hoverFill = "transparent";
        transparent = true;
        break;
      default:
        break;
    }

    if (segment !== "none") {
      hoverFill = themeColor("Selection");
    }

    if (instanceFill) {
      restFill = instanceFill;
      hoverFill = themeColor("SelectionHover");
      ink = instanceInk ?? contrastTextColor(instanceFill, textPrimary, textOnAccent);
    } else if (checked) {
      const checkedFill = segmentToggleColor || themeColor("Selection");
      restFill = checkedFill;
      hoverFill = themeColor("ToggledButtonHover");
      ink = contrastTextColor(checkedFill, textPrimary, textOnAccent);
    }

    if (instanceInk) {
      ink = instanceInk;
    }
    if (isPending && !disabled) {
      ink = themeColor("Error");
    }

    const pressedFill = pressedShade(restFill);
    const pressedInk = transparent ? ink : contrastTextColor(pressedFill, textPrimary, textOnAccent);

    return {
      restFill,
      hoverFill,
      pressedFill,
      border: instanceBorder ?? border,
      ink,
      pressedInk,
      dashed,
      transparent,
      pill,
      relief: !instanceBorder && !transparent && variant !== "panelButton" && !dashed,
    };
  });

  const cornerRadius = $derived(
    surface.pill
      ? "999px"
      : isCompact
        ? "var(--component-button-radius-compact)"
        : "var(--component-button-radius)",
  );
</script>

<button
  {...rest}
  {type}
  class="cui-button {className}"
  data-cui-component="Button"
  data-variant={variant}
  data-segment={segment}
  data-compact={isCompact ? "true" : "false"}
  data-checked={checked ? "true" : "false"}
  data-relief={surface.relief ? "true" : "false"}
  data-dashed={surface.dashed ? "true" : "false"}
  data-align={textAlign}
  aria-pressed={checkable ? checked : undefined}
  {disabled}
  style:--cui-button-radius={cornerRadius}
  style:--cui-button-fill={surface.restFill}
  style:--cui-button-hover={surface.hoverFill}
  style:--cui-button-pressed={surface.pressedFill}
  style:--cui-button-border={surface.border}
  style:--cui-button-ink={surface.ink}
  style:--cui-button-pressed-ink={surface.pressedInk}
  onclick={(event) => {
    if (disabled) return;
    if (checkable) {
      checked = !checked;
    }
    onclick?.(event);
  }}
>
  <span class="cui-button__content">
    {#if children}
      {@render children()}
    {/if}
  </span>
  {#if hasMenu}
    <svg class="cui-button__caret" width="10" height="10" viewBox="0 0 10 10" aria-hidden="true">
      <path
        d="M2 3.5 L5 6.5 L8 3.5"
        fill="none"
        stroke="currentColor"
        stroke-width="1.5"
        stroke-linecap="round"
        stroke-linejoin="round"
      />
    </svg>
  {/if}
  {#if isPending}
    <span class="cui-button__change" aria-hidden="true"></span>
  {/if}
</button>

<style>
  .cui-button {
    position: relative;
    display: inline-flex;
    align-items: center;
    justify-content: center;
    gap: var(--component-button-icon-gap);
    min-width: var(--component-button-min-width-default);
    height: calc(var(--semantic-geometry-control-height-px) + var(--primitive-spacing-2));
    padding-inline: var(--component-button-padding-horizontal);
    border: 1px solid var(--cui-button-border, transparent);
    border-radius: var(--cui-button-radius);
    background: var(--cui-button-fill);
    color: var(--cui-button-ink);
    font-family: inherit;
    font-size: var(--semantic-font-size-base);
    font-weight: var(--primitive-font-weight-bold);
    line-height: 1;
    white-space: nowrap;
    overflow: hidden;
    transition: background-color var(--primitive-motion-duration-hover)
      var(--primitive-motion-easing-out-cubic);
  }

  .cui-button[data-compact="true"] {
    min-width: var(--component-button-min-width-compact);
    height: var(--component-button-height-compact);
    padding-inline: var(--component-button-padding-horizontal-compact);
    font-size: var(--semantic-font-size-xs);
  }

  .cui-button[data-align="left"] {
    justify-content: flex-start;
    text-align: left;
  }

  .cui-button[data-dashed="true"] {
    border-style: dashed;
  }

  .cui-button[data-relief="true"]::before,
  .cui-button[data-relief="true"]::after {
    content: "";
    position: absolute;
    left: 0;
    right: 0;
    height: var(--component-button-relief-depth);
    background: linear-gradient(180deg, rgb(255 255 255 / 0.16), rgb(255 255 255 / 0));
    pointer-events: none;
  }

  .cui-button[data-relief="true"]::before {
    top: 0;
    border-radius: var(--cui-button-radius) var(--cui-button-radius) 0 0;
  }

  .cui-button[data-relief="true"]::after {
    bottom: 0;
    background: linear-gradient(180deg, rgb(0 0 0 / 0), rgb(0 0 0 / 0.2));
    border-radius: 0 0 var(--cui-button-radius) var(--cui-button-radius);
  }

  .cui-button:hover:not(:disabled) {
    background: var(--cui-button-hover);
  }

  .cui-button[data-relief="true"]:hover:not(:disabled)::before {
    background: linear-gradient(180deg, rgb(255 255 255 / 0.2), rgb(255 255 255 / 0));
  }

  .cui-button:active:not(:disabled) {
    background: var(--cui-button-pressed);
    color: var(--cui-button-pressed-ink);
  }

  .cui-button[data-relief="true"]:active:not(:disabled)::before {
    background: linear-gradient(180deg, rgb(0 0 0 / 0.2), rgb(0 0 0 / 0));
  }

  .cui-button[data-relief="true"]:active:not(:disabled)::after {
    display: none;
  }

  .cui-button[data-variant="primary"] {
    box-shadow:
      inset 0 5px 5px -3px rgb(0 0 0 / 0.2),
      inset 0 -10px 10px -8px rgb(0 0 0 / 0.25);
  }

  .cui-button:disabled {
    background: var(--semantic-color-surface-window);
    color: var(--semantic-color-text-dim);
  }

  .cui-button[data-relief="true"]:disabled::before {
    background: linear-gradient(180deg, rgb(255 255 255 / 0.06), rgb(255 255 255 / 0));
  }

  .cui-button[data-relief="true"]:disabled::after {
    background: linear-gradient(180deg, rgb(0 0 0 / 0), rgb(0 0 0 / 0.07));
  }

  .cui-button:focus-visible {
    outline-offset: calc(-1 * var(--component-button-focus-ring-width));
  }

  .cui-button[data-segment="middle"] {
    border-radius: 0;
  }

  .cui-button[data-segment="first"] {
    border-radius: var(--cui-button-radius) 0 0 var(--cui-button-radius);
  }

  .cui-button[data-segment="last"] {
    border-radius: 0 var(--cui-button-radius) var(--cui-button-radius) 0;
  }

  .cui-button__content {
    display: inline-flex;
    align-items: center;
    gap: var(--component-button-icon-gap);
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
  }

  .cui-button__caret {
    flex-shrink: 0;
  }

  .cui-button__change {
    position: absolute;
    right: var(--component-button-change-indicator-inset);
    bottom: var(--component-button-change-indicator-inset);
    width: var(--component-button-change-indicator-size);
    height: var(--component-button-change-indicator-size);
    border-radius: 50%;
    background: var(--semantic-color-accent-danger);
  }
</style>
