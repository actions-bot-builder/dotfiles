<script lang="ts">
  import {
    Button,
    ComboBox,
    ContextMenu,
    DataTable,
    ErrorToast,
    Menu,
    Toast,
    ToastStack,
    Tooltip,
    UndoToast,
  } from "commonui-svelte";
  import type { MenuEntry, TableColumn } from "commonui-svelte";

  // The popover layer is portalled to the body, so the capture is the whole
  // viewport with the trigger at a fixed spot. The capture script opens each
  // surface with the same gesture a user uses (click, hover, right-click).
  let { popup, width, height }: { popup: string; width: number; height: number } = $props();

  const menuItems = [
    { label: "Open", shortcut: "Ctrl+O" },
    { label: "Duplicate", shortcut: "Ctrl+D" },
    { separator: true },
    { label: "Delete", shortcut: "Del", disabled: true },
  ];

  const contextItems: MenuEntry[] = [
    { label: "Copy", shortcut: "Ctrl+C" },
    { label: "Paste", shortcut: "Ctrl+V", disabled: true },
    { separator: true },
    { label: "Select all", shortcut: "Ctrl+A" },
  ];

  const tableRows = [
    { id: "row-1", title: "Track 01 — Swim", artist: "Caribou", status: "Ready" },
    { id: "row-2", title: "Track 02 — Untrue", artist: "Burial", status: "Synced" },
    { id: "row-3", title: "Track 03 — Immunity", artist: "Jon Hopkins", status: "Missing" },
  ];

  const tableColumns: TableColumn[] = [
    { key: "title", header: "Title", width: 240, editable: true, editorType: "text" },
    { key: "artist", header: "Artist", width: 170 },
    {
      key: "status",
      header: "Status",
      width: 120,
      editable: true,
      editorType: "select",
      alwaysEdit: true,
      editorOptions: ["Ready", "Synced", "Missing", "New"],
    },
  ];
</script>

<div
  class="snapshot-canvas snapshot-popup"
  data-popup={popup}
  style:width="{width}px"
  style:height="{height}px"
>
  <div class="popup-stage">
    {#if popup === "menu"}
      <Menu items={menuItems} label="Popup menu" />
    {:else if popup === "combo-popup"}
      <ComboBox
        options={["All shows", "Still airing", "Archived"]}
        value="Still airing"
        label="Popup combo"
      />
    {:else if popup === "tooltip"}
      <Tooltip text="Open the item details" delay={0}>
        <Button compact>Hover for tooltip</Button>
      </Tooltip>
    {:else if popup === "context-menu"}
      <ContextMenu items={contextItems}>
        <div class="ctx-target">Right-click this panel</div>
      </ContextMenu>
    {:else if popup === "table-combo" || popup === "table-edit"}
      <DataTable rows={tableRows} columns={tableColumns} height="200px" />
    {:else if popup === "toasts"}
      <ToastStack>
        <Toast heading="Saved" body="Session persisted" severity="success" timeout={0} />
        <Toast heading="Scan finished" body="128 tracks added" severity="info" timeout={0} />
        <Toast heading="Two files skipped" body="Permission denied" severity="warning" timeout={0} />
        <Toast heading="Import failed" body="Unsupported codec" severity="error" timeout={0} />
        <UndoToast title="item.mkv" />
        <ErrorToast
          error={{
            httpStatus: 503,
            endpoint: "/api/items",
            method: "GET",
            errorCode: "unavailable",
            message: "The service is not responding.",
            rawResponse: '{"error":"unavailable"}',
          }}
        />
      </ToastStack>
    {:else}
      <span class="snapshot-unknown">unknown popup {popup}</span>
    {/if}
  </div>
</div>
