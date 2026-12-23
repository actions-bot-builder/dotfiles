import { defineConfig } from "vite";
import { svelte } from "@sveltejs/vite-plugin-svelte";
import wails from "@wailsio/runtime/plugins/vite";

// The library is a workspace package consumed as Svelte source, so Vite compiles
// its components with the app. It is excluded from pre-bundling: esbuild would
// copy the source into .vite/deps and lose the Svelte compilation.
export default defineConfig({
  server: {
    host: "127.0.0.1",
    port: Number(process.env.WAILS_VITE_PORT) || 9245,
    strictPort: true,
  },
  plugins: [svelte(), wails("./bindings")],
  optimizeDeps: {
    exclude: ["commonui-svelte"],
  },
  resolve: {
    conditions: ["browser"],
  },
  build: {
    sourcemap: false,
    target: "esnext",
    cssMinify: true,
    reportCompressedSize: false,
  },
  test: {
    environment: "jsdom",
    include: ["tests/**/*.test.ts"],
    setupFiles: ["./tests/setup.ts"],
  },
});
