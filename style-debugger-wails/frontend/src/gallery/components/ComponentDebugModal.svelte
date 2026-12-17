<script lang="ts">
  import {
    Button,
    CodeTextEdit,
    Dialog,
    SplitPane,
    TextInput,
    Tree,
    type TreeNode,
  } from "commonui-svelte";

  type Props = {
    open?: boolean;
  };

  let { open = $bindable(false) }: Props = $props();

  interface InspectedInfo {
    id: string;
    component: string;
    tag: string;
    rect: string;
    classes: string;
  }

  let filter = $state("");
  let selectedId = $state("");
  let details = $state<Record<string, InspectedInfo>>({});
  let treeNodes = $state<TreeNode[]>([]);
  let expandedIds = $state<string[]>([]);

  function scanDom() {
    if (typeof document === "undefined") return;
    const elements = Array.from(
      document.querySelectorAll("[data-cui-component]"),
    ).filter((el) => !el.closest(".cui-dialog"));

    const nextDetails: Record<string, InspectedInfo> = {};
    const q = filter.trim().toLowerCase();
    const nodes: TreeNode[] = [];

    elements.forEach((el, idx) => {
      const comp = el.getAttribute("data-cui-component") ?? "Widget";
      const tag = el.tagName.toLowerCase();
      const classes = el.className.toString().trim();
      const hay = `${comp} ${tag} ${classes}`.toLowerCase();
      if (q && !hay.includes(q)) return;

      const box = el.getBoundingClientRect();
      const id = `cui-node-${idx}`;
      nextDetails[id] = {
        id,
        component: comp,
        tag,
        rect: `${Math.round(box.width)}x${Math.round(box.height)} at ${Math.round(box.x)},${Math.round(box.y)}`,
        classes: classes || "(none)",
      };
      nodes.push({
        id,
        name: comp,
        type: nextDetails[id].rect,
      });
    });

    details = nextDetails;
    treeNodes = nodes;
    if (!selectedId && nodes[0]) {
      selectedId = nodes[0].id;
    }
  }

  $effect(() => {
    void filter;
    if (open) scanDom();
  });

  const selectedInfo = $derived(details[selectedId]);
  const detailText = $derived(
    selectedInfo
      ? `Component: ${selectedInfo.component}\nElement: <${selectedInfo.tag}>\nGeometry: ${selectedInfo.rect}\nClasses: ${selectedInfo.classes}`
      : "Select a component row to inspect its runtime geometry.",
  );
</script>

<Dialog
  bind:open
  title="Component debug tree"
  description="Live CommonUI components currently mounted in the gallery."
>
  <div class="dbg">
    <TextInput bind:value={filter} placeholder="Filter by component or class…" compact clearable />
    <div class="dbg__split">
      <SplitPane defaultSize={55} minSize={30}>
        {#snippet first()}
          <Tree nodes={treeNodes} bind:selectedId bind:expandedIds label="Component debug tree" />
        {/snippet}
        {#snippet second()}
          <CodeTextEdit value={detailText} readonly lineNumbersVisible={false} lineWrap />
        {/snippet}
      </SplitPane>
    </div>
  </div>
  {#snippet footer()}
    <Button compact onclick={scanDom}>Refresh</Button>
    <Button compact onclick={() => (open = false)}>Close</Button>
  {/snippet}
</Dialog>

<style>
  .dbg {
    display: flex;
    flex-direction: column;
    gap: var(--primitive-spacing-6);
    height: 360px;
  }

  .dbg__split {
    flex: 1 1 auto;
    min-height: 0;
  }
</style>
