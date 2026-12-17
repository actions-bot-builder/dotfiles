import { mount } from "svelte";
import "commonui-svelte/tokens.css";
import "commonui-svelte/styles/reset.css";
import "commonui-svelte/styles/base.css";
import "commonui-svelte/styles/utilities.css";
import "commonui-svelte/styles/accessibility.css";
import App from "./App.svelte";

const target = document.getElementById("app");
if (!target) {
  throw new Error("the gallery's mount point is missing from index.html");
}

export default mount(App, { target });
