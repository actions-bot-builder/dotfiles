import { mount } from "svelte";
import "commonui-svelte/tokens.css";
import "commonui-svelte/styles/reset.css";
import "commonui-svelte/styles/base.css";
import "commonui-svelte/styles/utilities.css";
import "commonui-svelte/styles/accessibility.css";
import "./snapshot.css";
import ItemHarness from "./ItemHarness.svelte";
import TabHarness from "./TabHarness.svelte";
import ShellHarness from "./ShellHarness.svelte";
import ModalHarness from "./ModalHarness.svelte";
import PopupHarness from "./PopupHarness.svelte";

// The item and its canvas come from `items.txt`, so the harness never guesses a
// size: the comparator hands it the same numbers the C++ suite published. The
// tab canvas is the C++ gallery's 1200x1000 snapshot canvas.
const params = new URLSearchParams(window.location.search);
const view = params.get("view");
const tab = params.get("tab");
const modal = params.get("modal");
const popup = params.get("popup");
const item = params.get("item") ?? "";
const width = Number(params.get("w") ?? 0);
const height = Number(params.get("h") ?? 0);

const target = document.getElementById("snapshot");
if (!target) {
  throw new Error("the snapshot mount point is missing from snapshots.html");
}

if (view === "shell") {
  mount(ShellHarness, { target, props: { width, height } });
} else if (view === "modal" && modal) {
  mount(ModalHarness, { target, props: { modal } });
} else if (view === "popup" && popup) {
  mount(PopupHarness, { target, props: { popup, width, height } });
} else if (tab) {
  mount(TabHarness, { target, props: { tab, width, height } });
} else {
  mount(ItemHarness, { target, props: { item, width, height } });
}
