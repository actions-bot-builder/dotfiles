<script lang="ts">
  import { Pane, PaneGroup, PaneResizer } from "paneforge";
  import type { Snippet } from "svelte";

  type Props = {
    direction?: "horizontal" | "vertical";
    defaultSize?: number;
    secondSize?: number;
    minSize?: number;
    gripVisible?: boolean;
    first?: Snippet;
    second?: Snippet;
    third?: Snippet;
  };

  let {
    direction = "horizontal",
    defaultSize = 32,
    secondSize,
    minSize = 10,
    gripVisible = true,
    first,
    second,
    third,
  }: Props = $props();

  const resolvedSecond = $derived(
    secondSize !== undefined ? secondSize : third ? Math.max(minSize, Math.floor((100 - defaultSize) / 2)) : 100 - defaultSize,
  );
  const resolvedThird = $derived(Math.max(minSize, 100 - defaultSize - resolvedSecond));
</script>

<!-- GripSplitter matching style_paint.cpp::paintSplitterGrip:
     surface fill, centered divider line interrupted around 3 accent dots. -->
<PaneGroup {direction} class="cui-split">
  <Pane defaultSize={defaultSize} {minSize} class="cui-split__pane">
    {#if first}
      {@render first()}
    {/if}
  </Pane>
  <PaneResizer
    class="cui-split__resizer"
    data-grip={gripVisible ? "true" : "false"}
  >
    {#if gripVisible}
      <span class="cui-split__line-before" aria-hidden="true"></span>
      <span class="cui-split__dots" aria-hidden="true">
        <span></span>
        <span></span>
        <span></span>
      </span>
      <span class="cui-split__line-after" aria-hidden="true"></span>
    {/if}
  </PaneResizer>
  <Pane defaultSize={resolvedSecond} {minSize} class="cui-split__pane">
    {#if second}
      {@render second()}
    {/if}
  </Pane>
  {#if third}
    <PaneResizer
      class="cui-split__resizer"
      data-grip={gripVisible ? "true" : "false"}
    >
      {#if gripVisible}
        <span class="cui-split__line-before" aria-hidden="true"></span>
        <span class="cui-split__dots" aria-hidden="true">
          <span></span>
          <span></span>
          <span></span>
        </span>
        <span class="cui-split__line-after" aria-hidden="true"></span>
      {/if}
    </PaneResizer>
    <Pane defaultSize={resolvedThird} {minSize} class="cui-split__pane">
      {@render third()}
    </Pane>
  {/if}
</PaneGroup>

<style>
  :global(.cui-split) {
    display: flex;
    flex-direction: row;
    width: 100%;
    height: 100%;
    min-height: 0;
  }

  :global(.cui-split[data-direction="vertical"]) {
    flex-direction: column;
  }

  :global(.cui-split__pane) {
    display: flex;
    flex-direction: column;
    min-width: 0;
    min-height: 0;
    overflow: hidden;
  }

  :global(.cui-split__resizer) {
    position: relative;
    display: flex;
    flex: 0 0 auto;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    width: var(--component-card-splitter-handle-width);
    background: var(--semantic-color-surface-default);
    cursor: col-resize;
  }

  :global(.cui-split[data-direction="vertical"]) :global(.cui-split__resizer) {
    width: 100%;
    height: var(--component-card-splitter-handle-width);
    flex-direction: row;
    cursor: row-resize;
  }

  :global(.cui-split[data-direction="vertical"]) :global(.cui-split__resizer[data-grip="false"]) {
    height: var(--component-card-splitter-handle-width-compact);
    background: transparent;
  }

  .cui-split__line-before,
  .cui-split__line-after {
    flex: 1;
    background: var(--semantic-color-border-default);
  }

  :global(.cui-split[data-direction="horizontal"]) .cui-split__line-before,
  :global(.cui-split[data-direction="horizontal"]) .cui-split__line-after {
    width: 1px;
  }

  :global(.cui-split[data-direction="vertical"]) .cui-split__line-before,
  :global(.cui-split[data-direction="vertical"]) .cui-split__line-after {
    height: 1px;
  }

  .cui-split__dots {
    display: flex;
    flex-direction: column;
    gap: 1.5px;
    padding: 5px;
  }

  :global(.cui-split[data-direction="vertical"]) .cui-split__dots {
    flex-direction: row;
  }

  .cui-split__dots span {
    width: 2px;
    height: 2px;
    border-radius: 50%;
    background: var(--semantic-color-border-hover);
  }
</style>
