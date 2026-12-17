import { defineConfig } from "vitest/config";
import { svelte } from "@sveltejs/vite-plugin-svelte";

// `resolve.conditions: ["browser"]` is what makes Svelte 5 resolve to its
// client runtime under jsdom; without it the components mount as server
// components and every test fails on a missing DOM effect.
export default defineConfig({
  plugins: [svelte()],
  resolve: { conditions: ["browser"] },
  test: {
    environment: "jsdom",
    include: ["tests/**/*.test.ts"],
    setupFiles: ["./tests/setup.ts"],
  },
});
