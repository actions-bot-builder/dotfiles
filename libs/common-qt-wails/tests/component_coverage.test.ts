/// <reference types="vite/client" />
import { describe, expect, it } from "vitest";

// Every component in the package must be exercised somewhere: either directly
// by a `.test.ts` file or through a harness `.svelte` the tests render. A new
// component without a test fails here instead of silently going uncovered.
// The files are read through Vite's raw glob so no Node typings are needed.
const componentModules = import.meta.glob<string>("../src/lib/components/*.svelte", {
  query: "?raw",
  import: "default",
  eager: true,
});

const testSources = Object.values(
  import.meta.glob<string>(["./*.test.ts", "./*.svelte"], {
    query: "?raw",
    import: "default",
    eager: true,
  }),
).join("\n");

const componentNames = Object.keys(componentModules).map((path) =>
  path.replace(/^.*\//, "").replace(/\.svelte$/, ""),
);

describe("component test coverage", () => {
  it("references every component from at least one test or test harness", () => {
    const uncovered = componentNames.filter(
      (name) => !new RegExp(`\\b${name}\\b`).test(testSources),
    );
    expect(uncovered).toEqual([]);
  });
});
