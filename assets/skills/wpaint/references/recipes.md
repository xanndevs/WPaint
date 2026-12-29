# WPaint recipes

## 1. Create, draw, preview, save

MCP tool calls (for example through a single `batch`):

```json
[
  { "op": "add_layer", "args": { "name": "Poster", "index": 0 } },
  { "op": "draw_shape", "args": { "shape": "rounded_rectangle", "rect": [40, 60, 280, 180], "style": "outline_fill", "pen_width": 6, "pen_color": "#1d3557", "fill_color": "#ffd166" } },
  { "op": "draw_shape", "args": { "shape": "ellipse", "rect": [290, 100, 220, 220], "style": "outline_fill", "pen_width": 6, "pen_color": "#1d3557", "fill_color": "#4cc2ff" } },
  { "op": "draw_stroke", "args": { "points": [[60, 430], [160, 400], [260, 440]], "tool": "brush", "size": 10, "color": "#118ab2" } },
  { "op": "draw_text", "args": { "rect": { "x": 50, "y": 10, "width": 600, "height": 44 }, "text": "Paint your ideas", "font_family": "Noto Sans", "font_size": 28, "bold": true, "color": "#1d3557" } }
]
```

Call it on a document:

```json
{
  "name": "batch",
  "arguments": {
    "document": "doc-1",
    "operations": [ ...the array above... ],
    "label": "Poster design"
  }
}
```

Then `render_preview`, inspect the returned image, and `save_document` with
`path: "art.wpa"` (and `overwrite: true` if replacing). `undo` on the batch
removes all of it in one step; a failure inside the batch changes nothing.

## 2. Polygon (freeform / magnetic) selection

Select a triangle whose points may lie outside the canvas:

```json
{
  "name": "set_selection",
  "arguments": {
    "document": "doc-1",
    "mode": "magnetic",
    "points": [[40, 40], [320, 80], [180, 300]]
  }
}
```

Fill only that polygon with a color:

```json
{
  "name": "fill_selection",
  "arguments": { "document": "doc-1", "color": "#ff8800" }
}
```

Cut and paste the polygon elsewhere. The copied pixels are transparent outside
the polygon. In one-shot CLI form:

```sh
wpaint-cli op art.wpa fill_selection \
  'points=[[40,40],[320,80],[180,300]]' color='#ff8800' \
  -o art.wpa --overwrite
```

Or in a batch that selects, cuts and pastes atomically:

```json
[
  { "op": "set_selection", "args": { "points": [[50, 50], [260, 40], [280, 220], [70, 190]] } },
  { "op": "copy_selection", "args": {} },
  { "op": "paste_clipboard", "args": { "x": 320, "y": 40, "new_layer": true } }
]
```

Note: `copy_selection` in a batch still writes the image clipboard used by
`paste_clipboard` on the same document. In MCP a `copy_selection` reply includes
the copied PNG as an image block.

## 3. Layers, folders, visibility

```json
[
  { "op": "add_folder", "args": { "name": "Sketch", "index": 0 } },
  { "op": "add_layer", "args": { "name": "Ink", "index": 1 } },
  { "op": "add_layer", "args": { "name": "Shade", "index": 2 } },
  { "op": "group_layers", "args": { "indices": [0], "folded": false } },
  { "op": "set_layer_visibility", "args": { "index": 0, "visible": false } }
]
```

Index 0 is topmost. Hiding a folder hides its children effectively while leaving
their own visibility flags untouched. A folder (or a child of a folded folder)
is not drawable; paint on a real layer.

## 4. Compose images on layers

1. Prepare images at the exact pixel size you need (pasting does not scale).
2. Put files inside the allowed workspace or send `image_base64`.
3. Paste each image with `new_layer: true`, then rename layers and read back
   `get_state` because each insertion shifts indices (new layers go to the top).

```json
{ "name": "paste_image", "arguments": { "image_path": "assets/card.png", "x": 100, "y": 120, "new_layer": true } }
```

When only one document is open, omit `document`. With multiple open documents,
always pass the id returned by `new_document` / `open_document`.

## 5. CLI batch for selection workflows

One-shot CLI commands do not retain session selection/colors/clipboard between
`op` calls. Either pass explicit overrides or use `batch`:

```sh
cat > ops.json <<'JSON'
[
  { "op": "set_selection", "args": { "points": [[20,20],[220,40],[200,240],[40,200]] } },
  { "op": "fill_selection", "args": { "color": "#4cc2ff" } },
  { "op": "clear_selection", "args": {} }
]
JSON
wpaint-cli batch art.wpa --ops ops.json -o art.wpa --overwrite
```

## 6. Output and safety checks

- `save_document` without `path` saves to the document's existing path.
- New explicit output paths require `overwrite: true` if the file exists.
- Paths outside the workspace are rejected for input and output alike.
- `export_image` flattens visible layers; non-alpha formats (JPEG/BMP/GIF) over
  white. Save `.wpa` first if layers must be preserved.
- `render_preview` returns a PNG content block; inspect it before declaring work
  done. For final verification, reopen the saved file with `open_document` or
  `wpaint-cli info`.
