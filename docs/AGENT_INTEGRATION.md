# Agent CLI and MCP integration

WPaint builds a shared headless core (`wpaint_core`) and three binaries:

- `wpaint` — the Qt desktop application
- `wpaint-cli` — one-shot headless editing with JSON output and batch/script mode
- `wpaint-mcp` — persistent stdio MCP server with tools, image previews, skill
  resources, undo/redo, and atomic batches

The AppImage exposes the agent binaries through `--cli` and `--mcp`:

```sh
./WPaint.AppImage --cli --help
./WPaint.AppImage --cli info art.wpa
./WPaint.AppImage --mcp --workspace /path/to/project
```

When running from a build tree use `./build/wpaint-cli` and `./build/wpaint-mcp`.
Snap users can invoke `snap run wpaint.wpaint-cli` and `snap run wpaint.wpaint-mcp`
(once the Snap is published). On Windows the binaries are `wpaint-cli.exe` and
`wpaint-mcp.exe`.

## CLI

```sh
wpaint-cli [options] <command> [arguments]
wpaint-cli --help
```

Commands:

| Command | Purpose |
| --- | --- |
| `tools` | List all MCP/CLI operation names and descriptions |
| `new [-o OUT]` | Create a new document (`--width`, `--height`, `--background`, `--transparent`) |
| `info FILE` | Print full document/layer state JSON |
| `render FILE [-o OUT]` | Render a PNG preview (`--width`, `--height`, `--layer`); without `-o` writes a temp file and reports the path |
| `export FILE -o OUT` | Export flattened PNG/JPEG/BMP/GIF |
| `op FILE OPERATION [key=value ...]` | Run one operation; use `-o OUT` to save the modified document or write an image result |
| `batch FILE --ops FILE\|JSON\|-` | Run operations atomically; use `-o OUT` to save after success |
| `skill list` | List agent skill install targets and resolved user/project folders |
| `skill show [--raw]` | Show the embedded WPaint skill bundle (`--raw` prints `SKILL.md`) |
| `skill export --output PATH [--flat]` | Export `PATH/wpaint/SKILL.md` + `references/`, or a single `SKILL.md` with `--flat` |
| `skill install --target ID\|all` | Install the skill into one or more agent folders |

Options: `--json` (default), `--human`, `--pretty`, `-o/--output`, `--overwrite`/`-f`,
`--workspace DIR`, `--allow-dir DIR`, `--args JSON` (extra arguments for `op`),
`--target ID`, `--project`, `--home DIR`, `--project-dir DIR`, `--flat`, `--raw`,
`--register-mcp` (opt-in), `--mcp-binary PATH`, `--mcp-workspace DIR`.

Values in `key=value` arguments are parsed as JSON when valid, otherwise as
strings, so both forms work:

```sh
wpaint-cli op art.wpa draw_stroke 'points=[[40,40],[200,120]]' tool=brush size=12 color='#e63946' -o art.wpa --overwrite
```

Batch example:

```json
[
  { "op": "add_layer", "args": { "name": "Sketch", "index": 0 } },
  { "op": "draw_shape", "args": { "shape": "ellipse", "rect": [80, 80, 240, 160], "style": "outline_fill", "fill_color": "#4cc2ff" } },
  { "op": "draw_text", "args": { "rect": [80, 20, 400, 60], "text": "Hello", "font_size": 28, "bold": true } }
]
```

```sh
wpaint-cli batch art.wpa --ops ops.json -o art.wpa --overwrite
```

Every edit is one undo entry. A batch is one atomic entry: if any operation
fails, all changes from the batch are rolled back and the output is not written.

### Selections in the CLI and MCP

Selection geometry is session state and is not stored in `.wpa` files. In a
one-shot CLI invocation, use `batch` for a multi-step selection workflow, or
pass an explicit one-shot `selection=[x,y,width,height]` rectangle override or
`points=[[x,y],...]` polygon override to a selection tool:

```sh
wpaint-cli op art.wpa fill_selection 'selection=[20,20,80,60]' color='#ff8800' -o art.wpa --overwrite
wpaint-cli op art.wpa fill_selection 'points=[[40,40],[260,60],[180,240]]' color='#4cc2ff' -o art.wpa --overwrite
```

All three GUI selection modes map to the headless API:

- **Rectangular** — `set_selection` with `rect` (object `{x,y,width,height}` or
  array `[x,y,width,height]`), or top-level `x`/`y`/`width`/`height`.
- **Freeform (lasso)** — `set_selection` with `points` tracing the closed loop.
- **Magnetic (polygon)** — `set_selection` with 3+ `points` (object or array
  points); straight segments connect vertices and the path is clipped to the
  canvas.

Optional `mode` accepts `rectangle`/`rectangular`, `freeform`, `lasso`,
`magnetic`, or `polygon` as a descriptive label. `get_state().selection` returns
`kind` (`rectangle` or `polygon`), `x/y/width/height` bounds, and `points` for
polygons. Polygon copy/cut/delete/fill/move/transform operations use masks, so
pixels outside the polygon remain transparent/untouched, and transform keeps the
selection path aligned with the pixels. CLI `info` after reopening a `.wpa` shows
`selection: null`, as expected.

### Portable agent skill install and export

The skill bundle lives in `assets/skills/wpaint/` and is embedded in all three
binaries. Install it for an agent or export it for another machine/OS:

```sh
wpaint-cli skill list
wpaint-cli skill install --target opencode
wpaint-cli skill install --target all --project
wpaint-cli skill install --target claude --overwrite --register-mcp \
  --mcp-binary /path/to/wpaint-mcp --mcp-workspace /path/to/art
wpaint-cli skill export --output /media/usb/agent-skills
wpaint-cli skill show --raw
```

Targets: `agents` (universal `.agents/skills`), `codex`, `opencode`, `claude`,
`cursor`, `copilot`, `gemini`, `devin`, `windsurf`, and `grok`. Each has a user
scope (`~/.…` / `%USERPROFILE%\.…`) and a project scope (`--project`, relative
to the current or `--project-dir` folder). `--target all` deduplicates shared
folders. Existing skill files are never overwritten unless `--overwrite` is
passed. `skill list` prints the exact resolved folders for the current machine.

MCP registration is **opt-in** via `--register-mcp` and is available
automatically for OpenCode (`opencode.json`), Claude Code (`~/.claude.json` /
`.mcp.json`), Cursor (`.cursor/mcp.json`), Gemini CLI (`.gemini/settings.json`),
and Codex (`config.toml`). JSON configs are merged and backed up as
`<file>.wpaint.bak`; Codex TOML is appended after a backup. Other clients get
manual setup instructions in the skill reference. The GUI **Preferences →
Agents** page offers the same install/export actions (including an opt-in MCP
checkbox) without a terminal. Full target and config paths:
`assets/skills/wpaint/references/install-targets.md` or the `wpaint://skill`
resource.

## MCP server

`wpaint-mcp --workspace /path/to/art [--allow-dir DIR]` speaks MCP JSON-RPC 2.0
over stdio, one message per line. It never writes logs to stdout. `initialize`
returns usage instructions, and `wpaint://skill` exposes the embedded skill.

Typical MCP client configuration (Claude Desktop/Code, Cursor, Gemini and
similar clients use `mcpServers`; Codex uses `[mcp_servers.wpaint]` TOML;
OpenCode uses `mcp.servers` in `opencode.json`):

```json
{
  "mcpServers": {
    "wpaint": {
      "command": "wpaint-mcp",
      "args": ["--workspace", "/home/you/projects/art"]
    }
  }
}
```

OpenCode:

```json
{
  "mcp": {
    "servers": {
      "wpaint": {
        "type": "local",
        "command": ["/path/to/wpaint-mcp", "--workspace", "/home/you/projects/art"]
      }
    }
  }
}
```

Use `./build/wpaint-mcp` while developing from the repository. The server
supports `initialize`, `tools/list`, `tools/call`, `resources/list`,
`resources/templates/list`, `resources/read`, `ping`, and `logging/setLevel`.

### Tools

The server exposes dedicated tools for:

- **Documents**: `new_document`, `open_document`, `close_document`,
  `list_documents`, `get_state`, `save_document`, `export_image`,
  `render_preview`, `undo`, `redo`, `batch`
- **Layers and folders**: `add_layer`, `add_folder`, `remove_layers`,
  `duplicate_layer`, `copy_layers`, `paste_layers`, `rename_layer`,
  `set_layer_visibility`, `set_layer_folded`, `set_active_layer`, `move_layer`,
  `group_layers`, `ungroup_layer`, `merge_down`, `merge_layers`,
  `set_background_color`
- **Session defaults**: `set_colors`, `set_brush`
- **Drawing**: `draw_stroke`, `fill`, `draw_shape`, `draw_text`, `pick_color`
- **Selection**: `set_selection`, `clear_selection`, `select_all`,
  `copy_selection`, `cut_selection`, `delete_selection`, `fill_selection`,
  `move_selection`, `transform_selection`, `paste_image`, `paste_clipboard`
- **Whole canvas**: `crop`, `resize_canvas`, `rotate_canvas`, `flip_canvas`,
  `invert_canvas`

Geometry inputs accept both object and array forms in schemas and runtime:
rectangles `{x,y,width,height}` / `[x,y,width,height]` (many tools also accept
top-level fields), points `{x,y}` / `[x,y]`, and points lists. A tool call
returns JSON text in the content block; errors set `isError: true` with
`{ "ok": false, "error": "..." }`. `render_preview` and `copy_selection`
additionally return an MCP `image` content block containing base64 PNG data.
`get_state` includes size, active layer, full layer/folder metadata (including
inherited visibility), selection geometry, colors, undo/redo state, and
clipboard metadata.

Documents stay open in memory by default and are referenced by `document` id
(`doc-1`, `doc-2`, ...). When only one document is open, `document` can be
omitted. Multiple documents can be open simultaneously.

### Resources

- `wpaint://documents` — JSON summary list of open documents
- `wpaint://documents/{document}` — JSON document state
- `wpaint://documents/{document}/preview.png` — PNG composite preview
- `wpaint://skill` — embedded `SKILL.md`
- `wpaint://skill/references/{file}` — `tool-catalog.md`, `recipes.md`,
  `pitfalls.md`, `install-targets.md`

Both `resources/list` and `resources/read` are supported; `resources/templates/list`
advertises the dynamic document/preview templates.

## Safety and undo

- Every pixel, layer, folder, canvas, and transform mutation is atomic and
  pushes one undo entry; `undo`/`redo` work per document. Selection, working
  colors, brush settings and clipboards are session state, as in the GUI.
- `batch` wraps many operations in one undo entry and rolls back completely on
  any error, including restoring selection/clipboard snapshot state.
- File access defaults to the server's current working directory plus every
  `--workspace` / `--allow-dir` root. Paths escaping those roots are rejected,
  including output paths. For CLI one-shot invocations, explicit input/output
  paths supplied on the command line are also allowed.
- Existing files are never overwritten unless `overwrite: true` / `--overwrite`
  is passed (saving the current document back to its own path is allowed).
- Extensionless paste/compose behavior: `paste_image` keeps native pixel size;
  new-layer pastes allocate full-canvas layers and grow the canvas if needed.
- `.wpa` projects use the existing format v3; documents round-trip with the GUI
  and layered export keeps the `index 0 = topmost` convention.
