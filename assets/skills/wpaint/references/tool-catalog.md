# WPaint MCP tool catalog

All tools accept an optional `document` id; it may be omitted when only one
document is open. Arguments are JSON objects. Rectangle inputs accept
`{x, y, width, height}` or `[x, y, width, height]`; points accept `{x, y}` or
`[x, y]`.

## Documents and output

| Tool | Main arguments | Notes |
| --- | --- | --- |
| `new_document` | `width`, `height`, `background`, `transparent` | Returns state with new `document` id. |
| `open_document` | `path`, `hide_background` | Opens `.wpa` or a flat image inside the allowed workspace. |
| `close_document` | `document` | Discards in-memory document and undo history. |
| `list_documents` | - | Summary of all open documents. |
| `get_state` | `document` | Full state: layers, selection, colors, undo/redo, clipboard metadata. |
| `save_document` | `path`, `overwrite` | `.wpa` keeps layers/folders. Saving to the current path does not need overwrite. |
| `export_image` | `path`, `overwrite` | Flattened PNG/JPEG/BMP/GIF. Non-alpha formats flatten over white. |
| `render_preview` | `width`, `height`, `layer` | Returns JSON metadata plus an MCP `image` block (PNG). |
| `undo` / `redo` | `steps` | Per document. Not allowed while a batch is open. |
| `batch` | `operations`, `label` | Runs document ops atomically; one undo entry; full rollback on failure. |

## Layers and folders

| Tool | Main arguments | Notes |
| --- | --- | --- |
| `add_layer` | `name`, `index` | Omit `index` or use -1 for the default paste position; index 0 is topmost. |
| `add_folder` | `name`, `index`, `folded` | Folder owns the entries after it according to `child_count`. |
| `remove_layers` | `indices` | Whole layer list snapshot undo. |
| `duplicate_layer` | `index` | Defaults to active layer. |
| `copy_layers` / `paste_layers` | `indices`, `cut`, `above`, `anchor` | Layer clipboard is separate from image clipboard. |
| `rename_layer` | `index`, `name` | Defaults to active layer. |
| `set_layer_visibility` | `index`, `visible` | Folder visibility is inherited by children. |
| `set_layer_folded` | `index`, `folded` | Folded folder contents are not drawable. |
| `set_active_layer` | `index` | Active layer receives drawing defaults. |
| `move_layer` | `from`, `count`, `to`, `into_folder` | `count` is the moved run length. |
| `group_layers` / `ungroup_layer` | `indices`, `folded`, `index` | Nested folders allowed. |
| `merge_down` / `merge_layers` | `index`, `indices` | Contiguous group merged into one layer. |
| `set_background_color` | `color` | Background strip is separate from layers. |

## Session defaults and drawing

| Tool | Main arguments | Notes |
| --- | --- | --- |
| `set_colors` | `primary`, `secondary` | Session state, not saved in `.wpa`. |
| `set_brush` | `size`, `style`, `shape_style` | `style`: round/square/spray/calligraphy; `shape_style`: outline/fill/outline_fill. |
| `draw_stroke` | `points`, `tool`, `size`, `brush_style`, `color`, `layer` | `tool`: pencil/brush/eraser. |
| `fill` | `point` or `x`/`y`, `color`, `tolerance`, `layer` | Flood fill on active/target layer. |
| `draw_shape` | `shape`, `rect` or `x/y/width/height` or `from`/`to`, style/colors, `layer` | Shapes: line, curve, rectangle, rounded_rectangle, ellipse, triangle, right_triangle, diamond, pentagon, arrow, pointing_arrow. |
| `draw_text` | `rect` or `x/y/width/height`, `text`, `font_family`, `font_size`, `bold`, `italic`, `underline`, `color`, `html`, `align`, `layer` | Text clipped to its rectangle; font must be installed on the machine. |
| `pick_color` | `point` or `x`/`y` | Samples visible composite (over white for transparency). |

## Selections and clipboard

Selection geometry is session state; it is not persisted in `.wpa`. All
selection tools accept an optional `selection` rectangle or `points` polygon
override for one-shot use.

| Tool | Main arguments | Notes |
| --- | --- | --- |
| `set_selection` | `rect` or `x/y/width/height` or `points`, `mode` | Rectangular or polygon (freeform lasso / magnetic). Points may be outside canvas; clipped. |
| `clear_selection` | - | Clears active selection. |
| `select_all` | - | Whole canvas rectangular selection. |
| `copy_selection` | optional override | Returns copied pixels as PNG image content; polygon copies are transparent outside. |
| `cut_selection` | optional override | Copies then erases selected pixels from active layer. |
| `delete_selection` | optional override | Erases selected pixels from active layer. |
| `fill_selection` | `color`, optional override | Fills rectangle or polygon selection. |
| `move_selection` | `dx`, `dy`, optional override | Moves selected pixels and updates selection geometry. |
| `transform_selection` | `width`, `height`, `rotate`, `flip`, `invert`, optional override | Resize/rotate/flip/invert selected pixels; selection geometry transforms too. |
| `paste_image` | `image_path` or `image_base64` or `image` data URL, `x`, `y`, `new_layer` | Pasting on a new layer inserts at top and selects the pasted rectangle. |
| `paste_clipboard` | `x`, `y`, `new_layer` | Pastes the image clipboard. |

## Workspace and canvas

| Tool | Main arguments | Notes |
| --- | --- | --- |
| `crop` | `rect` or active selection | Crops to rectangle; polygon selection uses its bounding box. |
| `resize_canvas` | `width`, `height`, `offset_x`, `offset_y` | Clears selection. |
| `rotate_canvas` | `degrees` | Rotates every non-background layer. |
| `flip_canvas` | `orientation` (horizontal/vertical) | Flips every non-background layer. |
| `invert_canvas` | - | Inverts layer colors and background color. |

## Result shape and resources

Most document tools return the full document state. Image-producing tools
(`render_preview`, `copy_selection`) return a text content block with JSON and
a second MCP content block with `mimeType: image/png` and base64 `data`.

Resources:

- `wpaint://documents` - JSON document list.
- `wpaint://documents/{document}` - document state JSON.
- `wpaint://documents/{document}/preview.png` - PNG preview.
- `wpaint://skill` and `wpaint://skill/references/...` - this skill bundle
  (`SKILL.md`, `tool-catalog.md`, `recipes.md`, `pitfalls.md`,
  `install-targets.md`).
