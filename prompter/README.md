# Prompter

Qt Widgets editor and validator for LLM repository patch/context JSON. The
schema lives at `prompter/aistudio_schema.json`.

## Run

```bash
make -C prompter run
```

Or install it with `make -C prompter install` and start `prompter` from the
application menu.

## Workflow

1. Paste a model response into the editor, or use **Load Clipboard**.
2. Validation and the dry run run automatically 0.5 s after the JSON changes.
   The editor and the validation report sit side by side; the editable paths
   table is below them. **Repair / Format** strips surrounding fences/prose
   where possible, repairs raw control characters, invalid backslash escapes,
   and trailing commas, then formats valid JSON.
3. Edit paths in the table. Changes are written back into the JSON immediately
   and re-trigger validation. Rows whose operations failed the dry run are
   listed first and labelled `FAILED`.
4. **Copy Corrected JSON** puts the formatted response on the clipboard.
   **Apply Patch** runs a fresh preflight and asks for confirmation:
   - Patch responses apply the operations, then gather the post-apply
     repository state and copy it with `wl-copy`.
   - Context responses gather the requested read-only context and copy it with
     `wl-copy`.

## Headless mode

```bash
prompter --input input.txt --no-clipboard .
```

Reads `input.txt`, validates it against `prompter/aistudio_schema.json`, then
gathers context or applies the patch. Use `--no-partial` for fail-fast patching.
Set `PROMPTER_SCHEMA` to override the schema path.

## Dependencies

- Qt 6 Widgets
- `rg` and `git` for context gathering and dry-run checks
- `wl-clipboard` (`wl-copy`) for clipboard output
- `libs/common-qt` for the editor, theme, clipboard and background tasks

## Tests

```bash
make -C prompter test
```

The suite covers JSON repair, schema validation, compact context output, patch
application (including partial-edit retry plans), symlink/path safety, and dry
run simulation.
