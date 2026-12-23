// Browser-only sample data. Under Wails the Go services own the rows and the
// tree; this exists so `pnpm dev` and the component tests run in a plain
// browser without the native runtime. It is deliberately small.

// Type aliases rather than interfaces: TanStack Table takes a
// Record<string, unknown> row, and only an alias gets TypeScript's implicit
// index signature, so a typed row can be handed to the table without a cast.
export type MediaRow = {
  id: string;
  title: string;
  artist: string;
  album: string;
  rating: number;
  status: string;
  duration: string;
};

export type TreeNode = {
  id: string;
  name: string;
  kind: string;
  type?: string;
  children?: TreeNode[];
};

export type Stats = {
  rows: number;
  folders: number;
  tracks: number;
};

const artists = ["Example Artist A", "Example Artist B", "Example Artist C", "Example Artist D"];
const albums = ["Example Album A", "Example Album B", "Example Album C", "Example Album D"];
const statuses = ["Ready", "Synced", "Missing", "New"];

export const previewRows: MediaRow[] = Array.from({ length: 60 }, (_, index) => {
  const seconds = 95 + ((index * 7) % 260);
  return {
    id: `row-${String(index + 1).padStart(5, "0")}`,
    title: `Track ${String(index + 1).padStart(2, "0")} — ${albums[index % albums.length]}`,
    artist: artists[index % artists.length]!,
    album: albums[index % albums.length]!,
    rating: (index % 10) + 1,
    status: statuses[index % statuses.length]!,
    duration: `${String(Math.floor(seconds / 60)).padStart(2, "0")}:${String(seconds % 60).padStart(2, "0")}`,
  };
});

export const previewTree: TreeNode[] = [
  {
    id: "library",
    name: "Music Library",
    kind: "1240 tracks",
    children: [
      {
        id: "library/electronic",
        name: "Electronic",
        kind: "412 tracks",
        children: [
          { id: "library/electronic/ambient", name: "Ambient", kind: "168 tracks" },
          { id: "library/electronic/idm", name: "IDM", kind: "244 tracks" },
        ],
      },
      {
        id: "library/trip-hop",
        name: "Trip Hop",
        kind: "286 tracks",
        children: [
          { id: "library/trip-hop/bristol", name: "Bristol", kind: "154 tracks" },
          { id: "library/trip-hop/downtempo", name: "Downtempo", kind: "132 tracks" },
        ],
      },
      {
        id: "library/playlists",
        name: "Playlists",
        kind: "18 lists",
        children: [
          { id: "library/playlists/focus", name: "Focus.xspf", kind: "XSPF" },
          { id: "library/playlists/late-night", name: "Late Night.xspf", kind: "XSPF" },
        ],
      },
    ],
  },
];

export const previewStats: Stats = { rows: previewRows.length, folders: 4, tracks: 6 };
