#pragma once

enum class ToolId {
    Select,
    Pencil,
    Brush,
    Eraser,
    Fill,
    Eyedropper,
    Text,
    Crop,
    Magnify,
    ShapeLine,
    ShapeCurve,
    ShapeRect,
    ShapeRounded,
    ShapeEllipse,
    ShapeTriangle,
    ShapeRightTriangle,
    ShapeDiamond,
    ShapePentagon,
    ShapeArrow,
    ShapePointingArrow,
};

enum class BrushStyle { Round, Square, Spray, Calligraphy };

constexpr int kSizeSliderMax = 64;
constexpr int kMaxBrushSize = 1000;

enum class ShapeStyle { Outline, Fill, OutlineFill };

enum class SelectionMode { Rectangular, Freeform, Magnetic };
