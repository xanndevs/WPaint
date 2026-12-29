---
name: wpaint
description: Create and edit layered images in WPaint through the local wpaint-mcp server or wpaint-cli. Use when asked to paint, draw shapes or text, organize layers and folders, make rectangular/freeform/magnetic selections, transform or crop artwork, render previews, or save/export .wpa, PNG, JPEG, BMP, or GIF files.
license: GPL-3.0-or-later
---

# WPaint image editing

WPaint is a native layered image editor for Linux with a Paint-style interface.
Its headless core powers three binaries: the Qt GUI (`wpaint`), a one-shot CLI
(`wpaint-cli`), and a persistent stdio MCP server (`wpaint-mcp`).

Use the MCP server when it is connected. Use `wpaint-cli` when you need a quick
one-shot operation or a shell fallback.

## MCP setup

Register the server with the workspace you want the agent to edit (opt-in):

```sh
wpaint-mcp --workspace /absolute/path/to/art
```

Generic MCP client configuration:

```json
{
  "mcpServers": {
    "wpaint": {
      "command": "wpaint-mcp",
      "args": ["--workspace", "/absolute/path/to/art"]
    }
  }
}
```

OpenCode stores local servers under `mcp.servers` in `opencode.json`:

```json
{
  "mcp": {
    "servers": {
      "wpaint": {
        "type": "local",
        "command": ["/absolute/path/to/wpaint-mcp", "--workspace", "/absolute/path/to/art"]
      }
    }
  }
}
```

File access is limited to the current working directory plus every
`--workspace` / `--allow-dir` directory. Existing files are never overwritten
unless you pass `overwrite: true` (the CLI flag is `--overwrite`).

The server also exposes its own skill files as resources:
`wpaint://skill` returns `SKILL.md`, and
`wpaint://skill/references/<file>` returns the supporting references.

### Install or export this skill

The same embedded skill can be installed for common agents or exported for
another machine (Linux, macOS, or Windows):

```sh
wpaint-cli skill list
wpaint-cli skill install --target all
wpaint-cli skill install --target opencode --project
wpaint-cli skill install --target claude --register-mcp
wpaint-cli skill export --output /media/usb/agent-skills
wpaint-cli skill show --raw
```

Targets: `agents` (universal `.agents/skills`), `codex`, `opencode`, `claude`,
`cursor`, `copilot`, `gemini`, `devin`, `windsurf`, `grok`. Existing files are
protected unless `--overwrite` is passed. `--register-mcp` is opt-in and only
supported automatically for `opencode`, `claude`, `cursor`, `gemini`, and
`codex`; it backs up existing config files before editing. On Windows the MCP
executable is `wpaint-mcp.exe`. See `references/install-targets.md` for every
path and config format.

## Core rules

1. **Documents are persistent and in-memory.** Create with `new_document` or
   open with `open_document`; keep the returned `document` id (`doc-1`, `doc-2`,
   ...). When only one document is open, `document` may be omitted. Save early
   with `save_document`; an unsaved document disappears when the server stops.
2. **Layer index 0 is topmost.** `add_layer` at index 0 puts a layer above the
   rest. Folders own the following `child_count` entries. Background is a
   separate, non-drawable strip; a group/folder is not a paint target.
3. **Every mutation is undoable.** Pixel, layer, folder, selection-pixel,
   transform, and canvas operations push one undo entry. `undo` / `redo` act on
   one document. Selection geometry, colors, brush defaults, and clipboards are
   session state and are not stored in `.wpa` files.
4. **Use `batch` for multi-step jobs.** A batch is one undo entry and fully
   rolls back if any operation fails. A sequence of separate tool calls is NOT
   transactional: earlier calls persist when a later call fails.
5. **Check errors.** MCP tool results set `isError: true` and return JSON with
   `{ "ok": false, "error": "..." }`. Do not assume a call succeeded.
6. **Inspect visually.** Call `render_preview` (optionally with `width`,
   `height`, or `layer`) and look at the returned image content. Save and reopen
   with `info` / `render_preview` to verify what is actually on disk.

## Argument shapes

Schemas accept BOTH object and array forms:

- Rectangle: `{"x": 10, "y": 20, "width": 100, "height": 50}` or
  `[10, 20, 100, 50]` (also flat `x`/`y`/`width`/`height` where documented).
- Point: `{"x": 10, "y": 20}` or `[10, 20]`.
- Points list: `[[x, y], ...]`; point objects are accepted too.
- Colors: `#RRGGBB`, `#AARRGGBB`, or CSS color names.
- Enumerations are lowercase snake_case (`outline_fill`, `right_triangle`,
  `pointing_arrow`, `horizontal`, ...).
- `batch.operations` is an array of `{ "op": "<tool name>", "args": { ... } }`.
  Nested operations cannot call `new_document`, `open_document`, `batch`, etc.

## Selection modes

WPaint supports three selection modes. The headless API represents all
non-rectangular selections as closed polygons clipped to the canvas:

- **Rectangular**: `set_selection` with `rect` (or `x/y/width/height`).
- **Freeform (lasso)**: `set_selection` with `points` tracing the freehand loop.
- **Magnetic (polygon)**: `set_selection` with `points` where straight segments
  connect each click; 3+ vertices are required.

Coordinates may extend outside the canvas; the polygon is clipped to it.
`get_state().selection` includes `kind` (`rectangle` or `polygon`),
`x/y/width/height` bounds, and `points` for polygons. Selection tools also
accept a one-shot `selection` rectangle override or `points` polygon override
(`copy_selection`, `cut_selection`, `delete_selection`, `fill_selection`,
`move_selection`, `transform_selection`). Pixels copied or cut from a polygon
are transparent outside the polygon.

## Typical workflow

1. `new_document` (`width`, `height`, optional `background` / `transparent`) or
   `open_document`.
2. `save_document` to a `.wpa` path inside the workspace.
3. Compose with `batch`:
   - add/rename layers first;
   - draw with `draw_stroke`, `draw_shape`, `draw_text`, `fill`;
   - use `set_selection` + `fill_selection` / `cut_selection` / `move_selection`
     / `transform_selection` for selection work.
4. `render_preview` and inspect the image.
5. `save_document` and/or `export_image` (PNG, JPEG, BMP, GIF; JPEG/BMP/GIF
   flatten over white). Use explicit `overwrite: true` for existing outputs.
6. `close_document` when finished if you no longer need the in-memory document.

## CLI fallback

```sh
wpaint-cli tools
wpaint-cli new --width 800 --height 600 -o art.wpa --overwrite
wpaint-cli info art.wpa
wpaint-cli op art.wpa draw_shape 'shape=ellipse' 'rect=[100,100,300,200]' \
  style=outline_fill fill_color='#4cc2ff' -o art.wpa --overwrite
wpaint-cli op art.wpa fill_selection 'points=[[40,40],[260,60],[180,240]]' \
  color='#ff8800' -o art.wpa --overwrite
wpaint-cli render art.wpa -o preview.png --overwrite
wpaint-cli batch art.wpa --ops ops.json -o art.wpa --overwrite
```

CLI output is JSON by default (`--pretty`, `--human` optional). `op` key=value
values are parsed as JSON when valid, otherwise as strings. One-shot selection
workflows need `batch` or the explicit `selection` / `points` overrides.

## References

Read these on demand:

- `references/tool-catalog.md` - grouped list of every MCP tool and its inputs.
- `references/recipes.md` - complete worked examples and batch scripts.
- `references/pitfalls.md` - hard-won lessons, error cases, and safety notes.
- `references/install-targets.md` - agent skill paths and MCP config formats per target and OS.
