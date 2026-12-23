<script lang="ts">
  import { Badge, Button, CheckBox, CodeTextEdit, ComboBox, Slider, SmallButton, TextInput, tokens } from "commonui-svelte";

  type Kind = "plain" | "keyword" | "string" | "comment" | "number" | "type" | "operator";
  interface Token {
    kind: Kind;
    text: string;
  }

  const source = `package gallery

// Gallery serves the style debugger's pages.
type Gallery struct {
\tRows  int
\tTree  []Node
}

func (g *Gallery) Sample(limit int) []Row {
\tif limit <= 0 {
\t\treturn nil
\t}
\treturn g.rows[:limit]
}`;

  const keywords = new Set([
    "package",
    "import",
    "func",
    "type",
    "struct",
    "return",
    "if",
    "else",
    "for",
    "range",
    "var",
    "const",
    "nil",
    "true",
    "false",
    "defer",
    "go",
  ]);

  // A small tokenizer, not a highlighting library: the page needs the same
  // four inks the Qt syntax highlighter uses, and nothing more.
  function tokenize(line: string): Token[] {
    const pattern =
      /(\/\/.*$)|("(?:[^"\\]|\\.)*"|`[^`]*`)|(\b\d+(?:\.\d+)?\b)|([A-Za-z_][A-Za-z0-9_]*)|([{}()[\]:.,;+\-*/=<>!]+)|(\s+)|(.)/g;
    const out: Token[] = [];
    for (const match of line.matchAll(pattern)) {
      const [text, comment, string, number, identifier, operator] = match;
      if (!text) continue;
      if (comment) out.push({ kind: "comment", text });
      else if (string) out.push({ kind: "string", text });
      else if (number) out.push({ kind: "number", text });
      else if (identifier) {
        out.push({
          kind: keywords.has(identifier)
            ? "keyword"
            : /^[A-Z]/.test(identifier)
              ? "type"
              : "plain",
          text,
        });
      } else if (operator) out.push({ kind: "operator", text });
      else out.push({ kind: "plain", text });
    }
    return out;
  }

  function escapeHtml(raw: string): string {
    return raw.replaceAll("&", "&amp;").replaceAll("<", "&lt;").replaceAll(">", "&gt;");
  }

  const colours: Record<Kind, string> = {
    plain: tokens["semantic.color.text.primary"],
    keyword: tokens["semantic.color.accent.violet"],
    string: tokens["semantic.color.accent.success-hover"],
    comment: tokens["semantic.color.text.dim"],
    number: tokens["semantic.color.accent.orange"],
    type: tokens["semantic.color.accent.info"],
    operator: tokens["semantic.color.text.secondary"],
  };

  const languageSamples: Record<string, string> = {
    Go: source,
    Markdown: "# Style Debugger Markdown Showcase\n\nHighlighted dynamically.\n\n## Features:\n- Semantic color palette\n- Item delegates & hit testing",
    "C++": "#include <common-qt/theme.h>\n#include <QApplication>\n\nint main(int argc, char *argv[]) {\n    QApplication app(argc, argv);\n    CommonUi::applyTheme(&app);\n    return app.exec();\n}",
    Python: "#!/usr/bin/env python3\nimport sys, json\n\ndef main():\n    print(json.dumps({\"status\": \"ok\", \"count\": 42}))",
    JSON: "{\n  \"application\": \"style-debugger\",\n  \"version\": \"2.0.0\"\n}",
  };

  let language = $state("Go");
  let code = $state(source);
  let lineWrap = $state(false);
  let fontSizePx = $state(13);
  let find = $state("");
  let replace = $state("");
  let matchCount = $derived(
    find.trim() === "" ? 0 : code.split("\n").filter((line) => line.includes(find)).length,
  );
  let lineCount = $derived(code === "" ? 0 : code.split("\n").length);
  let wordCount = $derived(code.trim() === "" ? 0 : code.trim().split(/\s+/).length);
  let highlightedHtml = $derived(
    code
      .split("\n")
      .map((line) =>
        tokenize(line)
          .map((tok) => `<span style="color:${colours[tok.kind]}">${escapeHtml(tok.text)}</span>`)
          .join(""),
      )
      .join("\n") + (code.endsWith("\n") ? "\n" : ""),
  );
</script>

<div class="editor">
  <div class="editor__find">
    <div style="width: 120px">
      <ComboBox
        compact
        options={Object.keys(languageSamples)}
        bind:value={language}
        label="Language Definition"
        onValueChange={(lang) => {
          code = languageSamples[lang] ?? source;
        }}
      />
    </div>
    <SmallButton onclick={() => (code = languageSamples[language] ?? source)}>Reset</SmallButton>
    <TextInput bind:value={find} placeholder="Find in file…" compact clearable />
    <TextInput bind:value={replace} placeholder="Replace with…" compact />
    <Button
      compact
      disabled={matchCount === 0}
      onclick={() => {
        if (find) code = code.replaceAll(find, replace);
      }}>Replace</Button
    >
    <CheckBox bind:checked={lineWrap} label="Line Wrap" />
    <div class="editor__font">
      <span class="cui-caption">Size: {fontSizePx}px</span>
      <!-- The Qt tab pins this slider to 100px instead of letting it expand. -->
      <div style="width: 100px">
        <Slider bind:value={fontSizePx} min={10} max={24} step={1} label="Code font size" />
      </div>
    </div>
    <span class="cui-caption">{matchCount} line(s) match</span>
  </div>

  <div class="editor__pane">
    <CodeTextEdit bind:value={code} {highlightedHtml} {lineWrap} {fontSizePx} />
  </div>

  <div class="editor__status">
    <span>Go · Ctrl+F for inline FindBar</span>
    <span class="cui-grow"></span>
    <Badge text="UTF-8" variant="neutral" compact />
    <span>Lines: {lineCount} · Words: {wordCount} · Chars: {code.length}</span>
    <span>Spaces: 4</span>
  </div>
</div>

<style>
  .editor {
    display: flex;
    flex-direction: column;
    gap: var(--primitive-spacing-8);
    height: 100%;
    padding: var(--primitive-spacing-8);
  }

  .editor__find {
    display: flex;
    align-items: center;
    gap: var(--primitive-spacing-6);
    flex: 0 0 auto;
    padding: var(--primitive-spacing-6) var(--primitive-spacing-8);
    background: var(--semantic-color-surface-elevated);
    border: var(--semantic-geometry-border-width) solid var(--semantic-color-border-subtle);
    border-radius: var(--primitive-radius-sm);
  }

  .editor__find :global(.cui-input) {
    width: 180px;
  }

  .editor__font {
    display: inline-flex;
    align-items: center;
    gap: var(--primitive-spacing-6);
  }

  .editor__pane {
    flex: 1 1 auto;
    min-height: 0;
  }

  .editor__status {
    display: flex;
    align-items: center;
    gap: var(--primitive-spacing-8);
    flex: 0 0 auto;
    height: 22px;
    padding-inline: var(--primitive-spacing-8);
    background: var(--semantic-color-surface-elevated);
    border: var(--semantic-geometry-border-width) solid var(--semantic-color-border-subtle);
    border-radius: var(--primitive-radius-sm);
    color: var(--semantic-color-text-secondary);
    font-size: var(--semantic-font-size-xs);
  }
</style>
