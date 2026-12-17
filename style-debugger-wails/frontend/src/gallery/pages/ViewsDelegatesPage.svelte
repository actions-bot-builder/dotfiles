<script lang="ts">
  import {
    Badge,
    Button,
    DataTable,
    SearchBar,
    SmallButton,
    StandardListView,
    Tree,
    type CardAction,
    type StandardListItem,
    type TableColumn,
    type TreeNode,
  } from "commonui-svelte";

  // Mirrors apps/style-debugger/src/tabs/views_delegates_tab.cpp: a search row,
  // then three fixed columns of list items, interactive/base card delegates,
  // and a folders tree above an editable table.
  let search = $state("");
  let selectedIds = $state(new Set<string>());
  let treeSelection = $state("");
  let treeExpanded = $state(["library", "shows"]);

  const listItems: StandardListItem[] = [
    {
      id: "media-library",
      title: "Media library",
      subtitle: "~/Videos",
      trailingText: "128 items",
      placeholderText: "NO THUMB",
      thumbnailText: "128 items",
      thumbnailSize: { width: 56, height: 36 },
      subtitleOnSecondLine: true,
      height: 64,
    },
    {
      id: "catalog-provider",
      title: "Catalog provider",
      subtitle: "External metadata",
      trailingText: "API",
      placeholderText: "NO THUMB",
      thumbnailText: "API",
      thumbnailSize: { width: 56, height: 36 },
      isPinned: true,
      subtitleOnSecondLine: true,
      height: 64,
    },
    {
      id: "last-garden",
      title: "The Last Garden",
      subtitle: "Poster not found",
      trailingText: "ERROR",
      placeholderText: "NO THUMB",
      thumbnailText: "ERROR",
      thumbnailSize: { width: 56, height: 36 },
      isError: true,
      subtitleOnSecondLine: true,
      height: 64,
    },
    {
      id: "theme-accent",
      title: "Theme accent",
      subtitle: "Blue palette token",
      trailingText: "#4263EB",
      swatch: "#88c98a",
      background: "transparent",
      height: 44,
    },
    {
      id: "recently-added",
      title: "Recently added",
      subtitle: "3 of 8 selected",
      trailingText: "GROUP",
      placeholderText: "NO THUMB",
      thumbnailText: "GROUP",
      thumbnailSize: { width: 56, height: 36 },
      borderDashed: true,
      background: "transparent",
      subtitleOnSecondLine: true,
      height: 64,
    },
    {
      id: "pinned-titles",
      title: "Pinned titles",
      subtitle: "Always shown first",
      trailingText: "PINNED",
      placeholderText: "NO THUMB",
      thumbnailText: "PINNED",
      thumbnailSize: { width: 56, height: 36 },
      isPinned: true,
      height: 64,
    },
  ];

  const cardActions: CardAction[] = [
    { id: 1, tooltip: "Delete", icon: "remove" },
    { id: 2, tooltip: "Pin", icon: "pin" },
    { id: 3, tooltip: "Play", icon: "play" },
  ];

  const cardItems: StandardListItem[] = Array.from({ length: 6 }, (_, index) => {
    const accent =
      index % 2 === 0
        ? "var(--semantic-color-accent-success)"
        : "var(--semantic-color-accent-primary)";
    return {
    id: `media-card-${index + 1}`,
    title: `Media Card Entry ${index + 1}`,
    subtitle: `Card Row ${index} • Interactive Area`,
    placeholderText: "NO THUMB",
    thumbnailText: "MEDIA",
    thumbnailSize: { width: 56, height: 32 },
    thumbnailBg: "transparent",
    subtitleOnSecondLine: true,
    accentColor: accent,
    border: accent,
    height: 52,
    };
  });

  const baseCards = [
    { title: "BaseCard Model Item #1", badge: "ACTIVE", variant: "success" as const, accent: "var(--semantic-color-accent-success)" },
    { title: "BaseCard Model Item #2", badge: "ENDED", variant: "danger" as const, accent: "var(--semantic-color-accent-warning)" },
    { title: "BaseCard Model Item #3", badge: "ACTIVE", variant: "success" as const, accent: "var(--semantic-color-accent-success)" },
  ];

  const treeNodes: TreeNode[] = [
    {
      id: "library",
      name: "Media library",
      isDir: true,
      columns: ["28 items", "Folder"],
      children: [
        {
          id: "shows",
          name: "Shows",
          isDir: true,
          columns: ["21 items", "Folder"],
          children: [
            {
              id: "garden-show",
              name: "The Last Garden",
              columns: ["24 episodes", "Show"],
              checkable: true,
              checked: true,
            },
          ],
        },
        { id: "movies", name: "Movies", isDir: true, columns: ["7 items", "Folder"] },
      ],
    },
  ];

  let tableRows = $state([
    { id: "tt01", title: "Example Series A", rating: "8.7", status: "Running" },
    { id: "tt02", title: "Example Movie: Part Two", rating: "8.6", status: "Ended" },
    { id: "tt03", title: "Example Series F", rating: "9.1", status: "Completed" },
    { id: "tt04", title: "Boring Film", rating: "4.8", status: "Archived" },
  ]);

  const tableColumns: TableColumn[] = [
    { key: "id", header: "ID", width: 113, editable: true, editorType: "text" },
    { key: "title", header: "Title", width: 113, editable: true, editorType: "text" },
    {
      key: "rating",
      header: "Rating",
      width: 113,
      align: "center",
      editable: true,
      editorType: "number",
    },
    {
      key: "status",
      header: "Status",
      width: 94,
      editable: true,
      editorType: "select",
      alwaysEdit: true,
      editorOptions: ["Running", "Ended", "Completed", "Archived"],
    },
  ];

  let filteredList = $derived(
    search.trim() === ""
      ? listItems
      : listItems.filter((item) =>
          `${item.title} ${item.subtitle ?? ""}`.toLowerCase().includes(search.toLowerCase()),
        ),
  );

  function handleCellEdit(row: { id: string } & Record<string, unknown>, key: string, value: unknown) {
    tableRows = tableRows.map((entry) =>
      entry.id === row.id ? { ...entry, [key]: value } : entry,
    );
  }
</script>

<div class="views">
  <div class="views__top">
    <div class="views__search">
      <SearchBar bind:value={search} placeholder="Filter items…" compact />
    </div>
    <SmallButton>Switch view</SmallButton>
    <SmallButton>Copy selection</SmallButton>
  </div>

  <div class="views__columns">
    <section class="views__col">
      <div class="views__label">List items</div>
      <div class="views__list">
        <StandardListView items={filteredList} bind:selectedIds multiSelect />
      </div>
    </section>

    <section class="views__col">
      <div class="views__label">InteractiveCardDelegate &amp;&amp; BaseCardDelegate:</div>
      <div class="views__cards">
        <StandardListView items={cardItems} cardActions={cardActions} />
      </div>

      <div class="views__base">
        {#each baseCards as card, index (card.title)}
          <div class="views__base-row">
            <span class="views__base-accent" style:background={card.accent}></span>
            <span class="views__base-thumb">CARD</span>
            <div class="views__base-text">
              <span class="views__base-title">{card.title}</span>
              <span class="views__base-subtitle">
                BaseCard subtitle • Season {index + 1}
                <Badge text={card.badge} variant={card.variant} compact />
              </span>
            </div>
            <Button compact>Open</Button>
          </div>
        {/each}
      </div>
    </section>

    <section class="views__col">
      <div class="views__label">Folders and items</div>
      <div class="views__tree">
        <Tree
          nodes={treeNodes}
          headers={["Name", "Count", "Type"]}
          bind:selectedId={treeSelection}
          bind:expandedIds={treeExpanded}
          label="Folders and items"
        />
      </div>

      <div class="views__label views__label--table">Editable table cells:</div>
      <div class="views__table">
        <DataTable
          rows={tableRows}
          columns={tableColumns}
          onCellEdit={handleCellEdit}
          height="100%"
        />
      </div>
    </section>
  </div>
</div>

<style>
  .views {
    display: flex;
    flex-direction: column;
    gap: var(--primitive-spacing-6);
    height: 100%;
    padding: var(--primitive-spacing-8);
    min-height: 0;
    /* The Qt tab page paints the default surface, not the window chrome. */
    background: var(--semantic-color-surface-default);
  }

  .views__top {
    display: flex;
    align-items: center;
    gap: var(--primitive-spacing-6);
    flex: 0 0 auto;
  }

  .views__search {
    flex: 1 1 auto;
    min-width: 0;
  }

  .views__columns {
    display: grid;
    grid-template-columns: 400fr 420fr 500fr;
    gap: var(--primitive-spacing-8);
    flex: 1 1 auto;
    min-height: 0;
  }

  .views__col {
    display: flex;
    flex-direction: column;
    gap: var(--primitive-spacing-4);
    min-height: 0;
    min-width: 0;
  }

  .views__label {
    flex: 0 0 auto;
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-xs);
    line-height: 18px;
  }

  .views__list {
    flex: 1 1 100%;
    min-height: 0;
    display: flex;
  }

  .views__list :global(.cui-listview),
  .views__cards :global(.cui-listview) {
    width: 100%;
  }

  .views__cards {
    flex: 1 1 50%;
    min-height: 0;
    display: flex;
  }

  /* The column lists are unframed; only their rows are cards. */
  .views :global(.cui-listview.cui-panel) {
    border: 0;
    border-radius: 0;
    box-shadow: none;
    background: transparent;
  }

  /* Card rows: 44px of content on a 52px pitch in the reference. */
  .views__cards :global(.cui-listview__row-outer) {
    padding-block: 4px;
  }

  .views :global(.cui-listview__action-btn:first-child) {
    color: var(--semantic-color-accent-danger-hover);
  }

  .views__base {
    flex: 1 1 50%;
    min-height: 0;
    display: flex;
    flex-direction: column;
    gap: var(--primitive-spacing-2);
    overflow: auto;
  }

  .views__base-row {
    position: relative;
    display: flex;
    align-items: center;
    gap: var(--primitive-spacing-8);
    flex: 0 0 auto;
    min-height: 48px;
    padding: 0 var(--primitive-spacing-8) 0 var(--primitive-spacing-14);
    background: var(--semantic-color-surface-window);
  }

  .views__base-accent {
    position: absolute;
    left: 0;
    top: 4px;
    bottom: 4px;
    width: 3px;
    border-radius: 1.5px;
  }

  .views__base-thumb {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    flex: 0 0 auto;
    width: 36px;
    height: 32px;
    border: 1px solid var(--component-list-artwork-border);
    border-radius: var(--component-list-artwork-radius);
    background: transparent;
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-2xs);
    font-weight: var(--primitive-font-weight-bold);
  }

  .views__base-text {
    display: flex;
    flex-direction: column;
    gap: 2px;
    flex: 1 1 auto;
    min-width: 0;
  }

  .views__base-title {
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-base);
    font-weight: var(--primitive-font-weight-bold);
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .views__base-subtitle {
    display: inline-flex;
    align-items: center;
    gap: var(--primitive-spacing-6);
    color: var(--semantic-color-accent-primary);
    font-size: var(--semantic-font-size-xs);
    white-space: nowrap;
  }

  .views__tree {
    flex: 1 1 50%;
    min-height: 120px;
    display: flex;
  }

  .views__tree :global(.cui-tree) {
    width: 100%;
  }

  .views__tree :global(.cui-tree__icon) {
    color: var(--semantic-color-text-secondary);
  }

  .views__label--table {
    margin-top: var(--primitive-spacing-2);
  }

  .views__table {
    flex: 1 1 50%;
    min-height: 150px;
    display: flex;
  }

  .views__table :global(.cui-table) {
    flex: 1 1 auto;
    width: 100%;
    /* The Qt table frame is inset from the column edge. */
    margin-left: var(--primitive-spacing-4);
  }
</style>
