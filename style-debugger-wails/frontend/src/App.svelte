<script lang="ts">
  import {
    IssuesDialog,
    MenuBar,
    SmallButton,
    StatusBar,
    TabBar,
    ToolBar,
    WindowChrome,
    type IssueEntry,
    type IssueSeverity,
    type MenuBarMenu,
    type StatusSeverity,
    type TabDefinition,
  } from "commonui-svelte";

  import { onDestroy, type Component } from "svelte";
  import { bridge, type Session } from "./platform/bridge";
  import type { Stats } from "./platform/fixtures";
  // The editor and the debug tree are on-demand tools; their code is fetched
  // the first time the user opens them instead of at window startup.

  // Each tab is its own chunk. Only the active page is parsed, evaluated and
  // mounted, so startup does not pay for eight galleries it may never show.
  const pageLoaders: Record<string, () => Promise<{ default: Component }>> = {
    standard: () => import("./gallery/pages/StandardWidgetsPage.svelte"),
    views: () => import("./gallery/pages/ViewsDelegatesPage.svelte"),
    components: () => import("./gallery/pages/ComponentsPage.svelte"),
    matrix: () => import("./gallery/pages/ComponentMatrixPage.svelte"),
    dialogs: () => import("./gallery/pages/DialogsToastsPage.svelte"),
    ratings: () => import("./gallery/pages/RatingsMetersPage.svelte"),
    theme: () => import("./gallery/pages/ThemeContrastPage.svelte"),
    editor: () => import("./gallery/pages/EditorSyntaxPage.svelte"),
  };

  let Page = $state<Component | null>(null);
  let ThemeEditor = $state<Component | null>(null);
  let DebugTree = $state<Component | null>(null);

  const tabs: TabDefinition[] = [
    { value: "standard", label: "Standard Widgets" },
    { value: "views", label: "Views & Delegates" },
    { value: "components", label: "Components" },
    { value: "matrix", label: "Component Matrix" },
    { value: "dialogs", label: "Dialogs & Toasts" },
    { value: "ratings", label: "Score Badges & Meters" },
    { value: "theme", label: "Theme & Contrast" },
    { value: "editor", label: "Editor & Syntax" },
  ];

  const validPages = new Set(tabs.map((tab) => tab.value));
  let page = $state("standard");
  let stats = $state<Stats>({ rows: 0, folders: 0, tracks: 0 });
  let session = $state<Session | null>(null);
  let maximized = $state(false);
  const developmentBuild =
    import.meta.env.VITE_DEV_BUILD === "1" || import.meta.env.MODE === "development";

  let statusMessage = $state("Ready");
  let statusSeverity = $state<StatusSeverity>("neutral");
  let statusTimer: ReturnType<typeof setTimeout> | null = null;

  let issueCounter = 1;
  let issues = $state<IssueEntry[]>([]);
  let issuesOpen = $state(false);
  let themeEditorOpen = $state(false);
  let debugTreeOpen = $state(false);

  let historyPast = $state<string[]>([]);
  let historyFuture = $state<string[]>([]);
  let lastEscapeMs = 0;
  let previousPage = "standard";
  let isNavigatingHistory = false;

  $effect(() => {
    const current = page;
    if (current !== previousPage && validPages.has(current)) {
      if (!isNavigatingHistory) {
        historyPast = [...historyPast.slice(-49), previousPage];
        historyFuture = [];
      }
      previousPage = current;
      if (session) {
        session = { ...session, page: current };
        bridge.saveSession(session).catch(() => {});
      }
    }
  });

  function showStatus(message: string, isError = false, severity?: StatusSeverity) {
    statusMessage = message;
    statusSeverity = severity ?? (isError ? "error" : "success");
    if (statusTimer) clearTimeout(statusTimer);
    statusTimer = setTimeout(() => {
      statusMessage = "Ready";
      statusSeverity = "neutral";
    }, isError ? 4000 : 3000);
  }

  function addSampleIssue(severity: IssueSeverity) {
    const isErr = severity === "error";
    issues = [
      ...issues,
      {
        key: `issue_${issueCounter++}`,
        severity,
        summary: isErr ? "Metadata unavailable" : "Some artwork is missing",
        detail: isErr
          ? "The catalog could not be reached. Try again."
          : "Artwork could not be found for three items.",
        count: 1,
        lastSeen: new Date().toISOString(),
      },
    ];
    showStatus("Issue added", false, "warning");
  }

  function undoNavigation() {
    const prev = historyPast[historyPast.length - 1];
    if (!prev) return;
    isNavigatingHistory = true;
    historyFuture = [...historyFuture, page];
    historyPast = historyPast.slice(0, -1);
    page = prev;
    queueMicrotask(() => {
      isNavigatingHistory = false;
    });
  }

  function redoNavigation() {
    const next = historyFuture[historyFuture.length - 1];
    if (!next) return;
    isNavigatingHistory = true;
    historyPast = [...historyPast, page];
    historyFuture = historyFuture.slice(0, -1);
    page = next;
    queueMicrotask(() => {
      isNavigatingHistory = false;
    });
  }

  const menus = $derived<MenuBarMenu[]>([
    {
      id: "file",
      label: "File",
      items: [
        {
          label: "Open Qt Desktop Services Docs",
          onselect: () => {
            void bridge.openUrl("https://doc.qt.io/qt-6/qdesktopservices.html");
          },
        },
        {
          label: "Reveal Home in File Manager",
          onselect: () => showStatus("Reveal Home requested"),
        },
        { separator: true },
        {
          label: "Component Debug Tree...",
          onselect: () => (debugTreeOpen = true),
        },
        { separator: true },
        {
          label: "Quit",
          shortcut: "Ctrl+Q",
          onselect: () => void bridge.close(),
        },
      ],
    },
    {
      id: "edit",
      label: "Edit",
      items: [
        {
          label: "Undo",
          shortcut: "Ctrl+Z",
          disabled: historyPast.length === 0,
          onselect: undoNavigation,
        },
        {
          label: "Redo",
          shortcut: "Ctrl+Shift+Z",
          disabled: historyFuture.length === 0,
          onselect: redoNavigation,
        },
      ],
    },
    {
      id: "issues",
      label: "Issues",
      items: [
        {
          label: "Add warning",
          onselect: () => addSampleIssue("warning"),
        },
        {
          label: "Add error",
          onselect: () => addSampleIssue("error"),
        },
        {
          label: "View issues",
          onselect: () => (issuesOpen = true),
        },
        {
          label: "Clear Issues",
          onselect: () => (issues = []),
        },
      ],
    },
  ]);

  const highestIssueSeverity = $derived<IssueSeverity>(
    issues.some((i) => i.severity === "error") ? "error" : "warning",
  );

  $effect(() => {
    if (!themeEditorOpen || ThemeEditor) return;
    void import("./gallery/components/ThemeEditorModal.svelte").then((module) => {
      ThemeEditor = module.default;
    });
  });

  $effect(() => {
    if (!debugTreeOpen || DebugTree) return;
    void import("./gallery/components/ComponentDebugModal.svelte").then((module) => {
      DebugTree = module.default;
    });
  });

  $effect(() => {
    const load = pageLoaders[page];
    if (!load) return;
    let cancelled = false;
    Page = null;
    load()
      .then((module) => {
        if (!cancelled) Page = module.default;
      })
      .catch(() => {});
    return () => {
      cancelled = true;
    };
  });

  $effect(() => {
    let cancelled = false;
    bridge
      .stats()
      .then((next) => {
        if (!cancelled) stats = next;
      })
      .catch(() => {});
    bridge
      .session()
      .then((loaded) => {
        if (cancelled) return;
        session = loaded;
        if (validPages.has(loaded.page)) {
          page = loaded.page;
        }
      })
      .catch(() => {});
    bridge
      .isMaximised()
      .then((state) => {
        if (!cancelled) maximized = state;
      })
      .catch(() => {});
    return () => {
      cancelled = true;
    };
  });

  onDestroy(() => {
    if (statusTimer) clearTimeout(statusTimer);
  });

  function handleWindowKeyDown(event: KeyboardEvent) {
    if ((event.ctrlKey || event.metaKey) && event.key.toLowerCase() === "q") {
      event.preventDefault();
      void bridge.close();
      return;
    }
    if (event.key === "Escape" && !issuesOpen && !themeEditorOpen && !debugTreeOpen) {
      const now = Date.now();
      if (now - lastEscapeMs <= 600) {
        void bridge.close();
      } else {
        lastEscapeMs = now;
      }
    }
  }
</script>

<svelte:window onkeydown={handleWindowKeyDown} />

<WindowChrome
  title="Style Debugger"
  {developmentBuild}
  {maximized}
  onMinimize={() => void bridge.minimise()}
  onToggleMaximize={async () => {
    maximized = await bridge.toggleMaximise();
  }}
  onClose={() => void bridge.close()}
>
  {#snippet icon()}
    <svg width="16" height="16" viewBox="0 0 24 24" aria-hidden="true">
      <g fill="none" stroke="#e6e9ef" stroke-linecap="round" stroke-linejoin="round">
        <rect x="2.8" y="3.6" width="13.4" height="11.6" rx="2" stroke-width="1.8" />
        <path d="M2.8 7.2h13.4M5.2 5.4h.01M7.2 5.4h.01" stroke-width="1.5" />
        <circle cx="14.6" cy="14.4" r="4.6" stroke-width="1.9" />
        <path d="M18 17.8 21.6 21.4" stroke-width="2.4" />
      </g>
    </svg>
  {/snippet}

  {#snippet menubar()}
    <MenuBar {menus} />
  {/snippet}

  {#snippet toolbar()}
    <ToolBar>
      <SmallButton
        variant="flat"
        disabled={historyPast.length === 0}
        onclick={undoNavigation}
      >
        <svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M9 14 4 9l5-5"/><path d="M4 9h10.5a5.5 5.5 0 0 1 5.5 5.5a5.5 5.5 0 0 1-5.5 5.5H11"/></svg> Undo
      </SmallButton>
      <SmallButton
        variant="flat"
        disabled={historyFuture.length === 0}
        onclick={redoNavigation}
      >
        <svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="m15 14 5-5-5-5"/><path d="M20 9H9.5A5.5 5.5 0 0 0 4 14.5A5.5 5.5 0 0 0 9.5 20H13"/></svg> Redo
      </SmallButton>
      <SmallButton onclick={() => (themeEditorOpen = true)}>
        <svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><circle cx="13.5" cy="6.5" r=".5" fill="currentColor"/><circle cx="17.5" cy="10.5" r=".5" fill="currentColor"/><circle cx="8.5" cy="7.5" r=".5" fill="currentColor"/><circle cx="6.5" cy="12.5" r=".5" fill="currentColor"/><path d="M12 2C6.5 2 2 6.5 2 12s4.5 10 10 10c.926 0 1.648-.746 1.648-1.688 0-.437-.18-.835-.437-1.125-.29-.289-.438-.652-.438-1.125a1.64 1.64 0 0 1 1.668-1.668h1.996c3.051 0 5.555-2.503 5.555-5.554C21.965 6.012 17.461 2 12 2z"/></svg> Theme editor
      </SmallButton>
    </ToolBar>
  {/snippet}

  <main class="app__body">
    <TabBar {tabs} bind:value={page}>
      {#snippet panel(value)}
        <div class="app__page">
          {#if Page}
            {#if value === "components" || value === "matrix"}
              <Page onStatus={showStatus} />
            {:else}
              <Page />
            {/if}
          {:else}
            <div class="app__loading cui-caption">Loading page…</div>
          {/if}
        </div>
      {/snippet}
    </TabBar>
  </main>

  {#snippet statusbar()}
    <StatusBar message={statusMessage} severity={statusSeverity}>
      {#snippet right()}
        <span class="app__stats">
          {stats.rows.toLocaleString()} table rows · {stats.folders} folders, {stats.tracks} tracks
        </span>
        {#if issues.length > 0}
          <button
            type="button"
            class="app__issues-btn"
            data-severity={highestIssueSeverity}
            title="Application Issues"
            onclick={() => (issuesOpen = true)}
          >
            {#if highestIssueSeverity === "error"}
              <svg width="13" height="13" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><circle cx="12" cy="12" r="10"/><line x1="12" x2="12" y1="8" y2="12"/><line x1="12" x2="12.01" y1="16" y2="16"/></svg>
            {:else}
              <svg width="13" height="13" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="m21.73 18-8-14a2 2 0 0 0-3.48 0l-8 14A2 2 0 0 0 4 21h16a2 2 0 0 0 1.73-3"/><path d="M12 9v4"/><path d="M12 17h.01"/></svg>
            {/if}
            <span>Issues ({issues.length})</span>
          </button>
        {/if}
      {/snippet}
    </StatusBar>
  {/snippet}
</WindowChrome>

{#if issuesOpen}
  <IssuesDialog bind:open={issuesOpen} {issues} onDismissAll={() => (issues = [])} />
{/if}
{#if themeEditorOpen && ThemeEditor}
  <ThemeEditor bind:open={themeEditorOpen} onStatus={showStatus} />
{/if}
{#if debugTreeOpen && DebugTree}
  <DebugTree bind:open={debugTreeOpen} />
{/if}

<style>
  :global(body) {
    background: transparent;
  }

  .app__body {
    flex: 1 1 auto;
    min-height: 0;
    padding: var(--primitive-spacing-8);
  }

  /* Qt tab pages add a 6px layout margin above a group box's own 18px inset. */
  .app__page :global(.cui-groupbox.cui-groupbox) {
    padding-top: 24px;
  }

  .app__page {
    height: 100%;
    min-height: 0;
    overflow: auto;
  }

  .app__loading {
    padding: var(--primitive-spacing-12);
  }

  .app__stats {
    color: var(--semantic-color-text-dim);
    font-size: var(--semantic-font-size-xs);
  }

  .app__issues-btn {
    display: inline-flex;
    align-items: center;
    gap: var(--primitive-spacing-4);
    height: 18px;
    padding-inline: var(--primitive-spacing-6);
    border-radius: var(--primitive-radius-xs);
    color: var(--semantic-color-text-primary);
    font-size: var(--semantic-font-size-xs);
  }

  .app__issues-btn:hover {
    background: var(--semantic-color-surface-selection);
  }

  .app__issues-btn[data-severity="warning"] {
    color: var(--semantic-color-accent-warning);
  }

  .app__issues-btn[data-severity="error"] {
    color: var(--semantic-color-accent-danger);
  }
</style>
