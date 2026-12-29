# WPaint MCP pitfalls and best practices

## Schema shapes

- Rectangles accept objects `{x, y, width, height}` or arrays
  `[x, y, width, height]`. Some tools also accept top-level `x`, `y`, `width`,
  `height`. When in doubt use the object form; it is accepted everywhere.
- Points accept `{x, y}` or `[x, y]`.
- Coordinates are document pixels, origin top-left. The canvas may extend into
  negative / outside coordinates for polygon vertices; selections are clipped
  to the canvas.
- `draw_text` needs a sufficiently tall rectangle or glyphs clip. Text uses
  fonts installed on the host; `Noto Sans`, `DejaVu Sans`, and `Liberation
  Sans` are common on Linux. There is no font upload tool.
- Shape styles are `outline`, `fill`, `outline_fill`; brush styles are `round`,
  `square`, `spray`, `calligraphy`; stroke tools are `pencil`, `brush`,
  `eraser`.

## Workspace and files

- MCP rejects paths outside the allowed roots (current working directory plus
  `--workspace` / `--allow-dir`). This applies to both input and output.
- Copy or generate temporary assets inside the workspace, or start the server
  with an explicit `--allow-dir` for a temp directory. `image_base64` avoids
  filesystem paths for input.
- Existing files are protected: pass `overwrite: true` for `save_document` /
  `export_image`, or `--overwrite` in the CLI. Saving to the document's current
  path is allowed without overwrite.
- Saving `.wpa` preserves layers and folders. PNG/JPEG/BMP/GIF exports are
  flattened composites.

## Session vs document state

- Selection, primary/secondary colors, brush defaults, and both clipboards are
  in-memory session state. They are not stored in `.wpa` and are reset by a new
  CLI process. MCP keeps them for the server lifetime per document/API.
- If a script makes several independent MCP calls and a later call fails, the
  earlier calls have already happened. Use the `batch` tool for atomic groups
  that must either all succeed or roll back completely. `batch` cannot call
  document-management tools (`new_document`, `open_document`, `close_document`,
  `list_documents`, `get_state`, `save_document`, `export_image`,
  `render_preview`, `undo`, `redo`, `batch`).
- Individual edits push one undo entry; one batch pushes one undo entry.
  `undo` / `redo` work per document and are rejected while a batch is open.

## Layers and composition

- Index 0 is topmost. `add_layer` and `paste_image(new_layer: true)` insert at
  the top; always verify indices with `get_state` after insertions.
- A folder is not drawable; children of a folded folder are also not drawable.
  Hidden folders hide children effectively without changing child flags.
- `paste_image` places pixels at native size; it does not scale. Pre-size
  assets externally when exact dimensions matter. New-layer pastes are
  full-canvas layers and grow the canvas if needed to the bottom-right.
- `set_active_layer` controls the default target for drawing; many tools also
  accept explicit `layer`.
- Transform tools (`move_selection`, `transform_selection`) work on selected
  pixels and keep polygon geometry in sync. `crop` uses the selection bounding
  rectangle.

## Visual verification and performance

- Use `render_preview` frequently; it returns an MCP `image` block along with
  JSON metadata. Previews are downscaled, so read the full-resolution saved
  output or capture with `wpaint --screenshot` for fine typography checks.
- Group multi-step edits into one `batch` to reduce round trips and undo noise.
  `get_state` returns a lot of JSON; use it when you need layers/selection but
  avoid dumping it unnecessarily into context.
- Keep documents open during an interactive session and save `.wpa`
  checkpoints. Close documents when done to free memory.
- The GUI and MCP share the same core (`wpaint_core`). A `.wpa` saved by MCP
  opens in the GUI; use `wpaint --screenshot out.png [--light|--dark] file.wpa`
  for headless GUI captures.
