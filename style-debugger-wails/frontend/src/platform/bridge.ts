// The application's one seam to Go. CommonUI must never import a Wails
// binding; a page asks this module for data, and the module decides whether the
// native services or the browser fixtures answer.

import {
  previewRows,
  previewStats,
  previewTree,
  type MediaRow,
  type Stats,
  type TreeNode,
} from "./fixtures";

export interface Session {
  page: string;
  theme: string;
  score: number;
  width: number;
  height: number;
}

export interface GalleryBridge {
  /** True when the page is running inside the Wails window. */
  readonly native: boolean;
  rows(offset: number, limit: number): Promise<{ rows: MediaRow[]; total: number }>;
  tree(): Promise<TreeNode[]>;
  stats(): Promise<Stats>;
  session(): Promise<Session>;
  saveSession(next: Session): Promise<void>;
  minimise(): Promise<void>;
  toggleMaximise(): Promise<boolean>;
  isMaximised(): Promise<boolean>;
  close(): Promise<void>;
  openUrl(url: string): Promise<void>;
  chooseDirectory(title?: string): Promise<string | null>;
}

const DEFAULT_SESSION: Session = {
  page: "standard",
  theme: "dark",
  score: 7.25,
  width: 1440,
  height: 920,
};

declare global {
  interface Window {
    _wails?: unknown;
  }
}

function isNative(): boolean {
  return typeof window !== "undefined" && window._wails !== undefined;
}

// Imported lazily so a plain browser build never evaluates the generated
// bindings module, which expects the Wails runtime to be injected.
async function services() {
  return import(
    "../../bindings/github.com/actions-bot-builder/dotfiles/style-debugger-wails/internal/services/index.js"
  );
}

async function runtime() {
  return import("@wailsio/runtime");
}

if (isNative()) {
  void runtime();
}

function nativeBridge(): GalleryBridge {
  return {
    native: true,
    async rows(offset, limit) {
      const { GalleryService } = await services();
      const page = await GalleryService.Rows(offset, limit);
      return { rows: page.rows ?? [], total: page.total };
    },
    async tree() {
      const { GalleryService } = await services();
      const nodes = (await GalleryService.Tree()) ?? [];
      // Go encodes an absent child list as null; the component's type says
      // "absent", so the boundary is where the two shapes are reconciled.
      const normalise = (node: (typeof nodes)[number]): TreeNode => ({
        id: node.id,
        name: node.name,
        kind: node.kind,
        type: node.kind,
        children: node.children?.map(normalise),
      });
      return nodes.map(normalise);
    },
    async stats() {
      const { GalleryService } = await services();
      return await GalleryService.Stats();
    },
    async session() {
      const { SettingsService } = await services();
      return await SettingsService.Get();
    },
    async saveSession(next) {
      const { SettingsService } = await services();
      await SettingsService.Save(next);
    },
    async minimise() {
      const { Window } = await runtime();
      await Window.Minimise();
    },
    async toggleMaximise() {
      const { Window } = await runtime();
      await Window.ToggleMaximise();
      return await Window.IsMaximised();
    },
    async isMaximised() {
      const { Window } = await runtime();
      return await Window.IsMaximised();
    },
    async close() {
      const { Window } = await runtime();
      await Window.Close();
    },
    async openUrl(url) {
      const { Browser } = await runtime();
      await Browser.OpenURL(url);
    },
    async chooseDirectory(title = "Select Folder") {
      try {
        const { Dialogs } = await runtime();
        if (Dialogs && typeof (Dialogs as any).OpenFile === "function") {
          const builder = (Dialogs as any).OpenFile({ CanChooseDirectories: true, Title: title });
          if (builder && typeof builder.PromptForSingleSelection === "function") {
            const res = await builder.PromptForSingleSelection();
            return res || null;
          }
          if (builder && typeof builder.then === "function") {
            const res = await builder;
            return res || null;
          }
        }
      } catch (err) {
        console.warn("chooseDirectory:", err);
      }
      return null;
    },
  };
}

function previewBridge(): GalleryBridge {
  let previewMaximised = false;
  return {
    native: false,
    async rows(offset, limit) {
      const start = Math.max(0, offset);
      return {
        rows: previewRows.slice(start, start + Math.max(0, limit)),
        total: previewRows.length,
      };
    },
    async tree() {
      const normalise = (node: TreeNode): TreeNode => ({
        ...node,
        type: node.type ?? node.kind,
        children: node.children?.map(normalise),
      });
      return previewTree.map(normalise);
    },
    async stats() {
      return previewStats;
    },
    async session() {
      return { ...DEFAULT_SESSION };
    },
    async saveSession() {
      // Nothing to persist outside the native window; the gallery still runs.
    },
    async minimise() {},
    async toggleMaximise() {
      previewMaximised = !previewMaximised;
      return previewMaximised;
    },
    async isMaximised() {
      return previewMaximised;
    },
    async close() {},
    async openUrl(url) {
      if (typeof window !== "undefined" && typeof window.open === "function") {
        window.open(url, "_blank", "noopener,noreferrer");
      }
    },
    async chooseDirectory(title = "Select Folder") {
      if (typeof window !== "undefined" && typeof window.prompt === "function") {
        return window.prompt(title, "/srv/media") || null;
      }
      return "/srv/media";
    },
  };
}

export const bridge: GalleryBridge = isNative() ? nativeBridge() : previewBridge();
