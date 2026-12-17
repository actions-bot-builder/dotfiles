<script lang="ts">
  import type { Snippet } from "svelte";
  import { Check } from "@lucide/svelte";

  type Props = {
    title: string;
    checkable?: boolean;
    checked?: boolean;
    children?: Snippet;
  };

  let {
    title,
    checkable = false,
    checked = $bindable(true),
    children,
  }: Props = $props();
</script>

<section class="cui-groupbox" data-checked={checked}>
  <div class="cui-groupbox__frame" aria-hidden="true"></div>
  <div class="cui-groupbox__title">
    {#if checkable}
      <button
        type="button"
        class="cui-groupbox__check"
        role="checkbox"
        aria-checked={checked}
        aria-label={title}
        onclick={() => (checked = !checked)}
      >
        {#if checked}
          <Check stroke-width={1.5} class="cui-groupbox__tick" />
        {/if}
      </button>
    {/if}
    <span class="cui-groupbox__label">{title}</span>
  </div>
  <div
    class="cui-groupbox__content"
    inert={checkable && !checked ? true : undefined}
    data-disabled={checkable && !checked ? "true" : "false"}
  >
    {#if children}
      {@render children()}
    {/if}
  </div>
</section>

<style>
  /* PE_FrameGroupBox: a 1px frame whose top edge is interrupted by the title,
     which sits *on* the line rather than in a filled header. */
  .cui-groupbox {
    position: relative;
    display: flex;
    flex-direction: column;
    gap: var(--primitive-spacing-8);
    /* Qt's standalone QGroupBox puts its content 16px below the frame top and
       leaves a 14px bottom inset; tab pages add their own layout margin. */
    padding: 18px var(--primitive-spacing-12) 14px;
    min-width: 0;
  }

  .cui-groupbox__frame {
    position: absolute;
    top: 8px;
    right: 0;
    bottom: 0;
    left: 0;
    border: var(--semantic-geometry-border-width) solid
      var(--semantic-color-border-artwork);
    border-radius: var(--primitive-radius-base);
    pointer-events: none;
  }

  .cui-groupbox__title {
    position: absolute;
    top: 0;
    left: var(--primitive-spacing-8);
    display: flex;
    align-items: center;
    gap: var(--primitive-spacing-6);
    height: 16px;
    padding-inline: var(--primitive-spacing-4);
    background: var(--semantic-color-surface-window);
  }

  .cui-groupbox__label {
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-base);
  }

  .cui-groupbox__check {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    width: var(--component-choice-checkbox-size);
    height: var(--component-choice-checkbox-size);
    border: var(--semantic-geometry-border-width) solid
      var(--semantic-color-border-default);
    border-radius: var(--component-choice-checkbox-radius);
    background: var(--semantic-color-surface-default);
  }

  .cui-groupbox__check[aria-checked="true"] {
    border-color: var(--semantic-color-accent-primary);
    background: var(--semantic-color-surface-selection);
  }

  :global(.cui-groupbox__tick) {
    width: 82%;
    height: 82%;
    color: var(--semantic-color-text-primary);
  }

  .cui-groupbox__content {
    display: flex;
    flex-direction: column;
    /* Qt's group layout spaces children 8px apart. */
    gap: var(--primitive-spacing-8);
    min-width: 0;
  }

  .cui-groupbox__content[inert],
  .cui-groupbox__content[data-disabled="true"] {
    opacity: 0.55;
    pointer-events: none;
  }
</style>
