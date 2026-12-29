#include "SettingsDialog.h"
#include "ColorDialog.h"
#include "FluentCombo.h"
#include "FluentSwitch.h"
#include "PalettePresets.h"
#include "Settings.h"
#include "SettingsPage.h"
#include "SettingsRow.h"
#include "SettingsSwatchButton.h"
#include "Skill.h"
#include "Theme.h"
#include "Tool.h"

#include <QAbstractButton>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QVBoxLayout>

namespace {

const QList<BrushStyle> kBrushStyles = {BrushStyle::Round, BrushStyle::Square,
                                        BrushStyle::Spray, BrushStyle::Calligraphy};

const QList<ShapeStyle> kShapeStyles = {ShapeStyle::Outline, ShapeStyle::Fill,
                                        ShapeStyle::OutlineFill};

QString brushStyleName(BrushStyle s) {
    switch (s) {
    case BrushStyle::Round: return QObject::tr("Round");
    case BrushStyle::Square: return QObject::tr("Square");
    case BrushStyle::Spray: return QObject::tr("Spray");
    case BrushStyle::Calligraphy: return QObject::tr("Calligraphy");
    }
    return QString();
}

QString shapeStyleName(ShapeStyle s) {
    switch (s) {
    case ShapeStyle::Outline: return QObject::tr("Outline");
    case ShapeStyle::Fill: return QObject::tr("Fill");
    case ShapeStyle::OutlineFill: return QObject::tr("Outline and fill");
    }
    return QString();
}

// A page is a title, a one-line explanation of what the section is for, and then
// as much scrolling content as it needs. Only the content scrolls, so the
// section heading stays put while a long page is scrolled.
QWidget* makePage(const QString& title, const QString& subtitle, QVBoxLayout** outBody) {
    const auto& t = Theme::tokens();
    auto* page = new QWidget;
    page->setObjectName("SettingsPage");
    auto* root = new QVBoxLayout(page);
    // Breathing room on the left of the text column, so the page heading does
    // not sit flush against the rail it belongs to.
    root->setContentsMargins(t.pad * 3, t.pad, 0, 0);
    root->setSpacing(2);

    auto* heading = new QLabel(title, page);
    heading->setObjectName("SettingsPageTitle");
    root->addWidget(heading);

    if (!subtitle.isEmpty()) {
        auto* sub = new QLabel(subtitle, page);
        sub->setObjectName("SettingsPageSub");
        sub->setWordWrap(true);
        root->addWidget(sub);
    }

    auto* scroll = new QScrollArea(page);
    scroll->setObjectName("SettingsScroll");
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* body = new QWidget;
    // Not "SettingsPage" either: that name is the page above this, and two
    // widgets sharing an object name leaves the stylesheet -- and any
    // findChild by name -- guessing which one it has.
    body->setObjectName("SettingsPageBody");
    auto* bodyLayout = new QVBoxLayout(body);
    // The right margin is wider than the left because a row's control sits at
    // the right-hand end of the body: with only a pad there, a Shortcuts key cap
    // ends up underneath the scrollbar.
    bodyLayout->setContentsMargins(0, t.pad, t.pad * 3, t.pad * 2);
    bodyLayout->setSpacing(2);
    scroll->setWidget(body);
    root->addWidget(scroll, 1);

    *outBody = bodyLayout;
    return page;
}

// The stored value for the new-canvas-size row. The dropdown shows a sentence and
// saves the pair, so the two lists are index-aligned: the list order is the
// display order, not the value.
const QStringList kCanvasSizes = {"400x400", "800x600", "1280x720", "1920x1080", QString()};

// The space above a group heading comes from here, not from a padding in the
// stylesheet. A label's height does not always grow to fit a stylesheet padding
// on a short window, and a heading whose top is sliced off by the scroll viewport
// reads as a rendering fault rather than as a heading.
QLabel* sectionHeader(const QString& text, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    label->setObjectName("SettingsSection");
    if (auto* layout = qobject_cast<QVBoxLayout*>(parent->layout()))
        layout->addSpacing(Theme::tokens().pad);
    return label;
}

} // namespace

using Desc = SettingsDialog::Description;

// A row whose control is a FluentSwitch. `out` is handed back so the caller can
// seed it from the table without reaching into the widget.
QWidget* makeSwitch(SettingsRow* row) { return new FluentSwitch(row); }

ColorSwatchButton* colorSwatchOf(QWidget* host, int index) {
    if (auto* one = qobject_cast<ColorSwatchButton*>(host))
        return index == 0 ? one : nullptr;
    return host->findChildren<ColorSwatchButton*>().value(index);
}

SettingsDialog::SettingsDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(tr("Preferences"));
    setModal(true);
    resize(880, 600);
    setMinimumSize(680, 480);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto* header = new QWidget(this);
    auto* headerLayout = new QVBoxLayout(header);
    headerLayout->setContentsMargins(Theme::tokens().pad * 2, Theme::tokens().pad * 2,
                                     Theme::tokens().pad * 2, Theme::tokens().pad);
    headerLayout->setSpacing(2);
    auto* title = new QLabel(tr("Preferences"), header);
    title->setObjectName("DialogHeader");
    auto* subtitle = new QLabel(
        tr("WPaint %1 — how the editor behaves, what a new document starts as, "
           "and what every key does.")
            .arg(QLatin1String(WP_VERSION)),
        header);
    subtitle->setObjectName("PreferencesHint");
    headerLayout->addWidget(title);
    headerLayout->addWidget(subtitle);
    root->addWidget(header);

    auto* body = new QHBoxLayout;
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(0);

    m_nav = new QListWidget(this);
    m_nav->setObjectName("SettingsNav");
    m_nav->setFixedWidth(Theme::tokens().settingsNavW);
    m_nav->setFrameShape(QFrame::NoFrame);
    m_nav->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    body->addWidget(m_nav);

    m_pages = new QStackedWidget(this);
    body->addWidget(m_pages, 1);
    root->addLayout(body, 1);

    buildBehaviorPage();
    buildDefaultsPage();
    buildAgentsPage();
    buildShortcutsPage();
    buildAboutPage();

    connect(m_nav, &QListWidget::currentRowChanged, m_pages, &QStackedWidget::setCurrentIndex);
    m_nav->setCurrentRow(0);

    auto* hint = new QLabel(
        tr("Settings apply on OK; Cancel leaves them unchanged. Agent skill actions "
           "happen immediately."),
        this);
    hint->setObjectName("PreferencesHint");
    hint->setContentsMargins(Theme::tokens().pad * 2, 0, 0, 0);

    auto* buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::RestoreDefaults,
        this);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        // Every control is staged. Restore Defaults loads the default values
        // into the controls without applying them, so Cancel stays a true no-op
        // and a defaulted dialog still starts from a clean default base on OK.
        SettingsValues v = m_restoreDefaults ? SettingsValues{} : Settings::values();
        for (auto it = m_writers.constBegin(); it != m_writers.constEnd(); ++it) {
            auto c = m_controls.constFind(it.key());
            if (c != m_controls.constEnd())
                it.value()(v, *c);
        }
        if (m_shortcuts)
            v.shortcuts = m_shortcuts->overrides();
        Settings::apply(v);
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &SettingsDialog::reject);
    connect(buttons, &QDialogButtonBox::clicked, this, [this, buttons](QAbstractButton* b) {
        if (buttons->buttonRole(b) != QDialogButtonBox::ResetRole)
            return;
        m_restoreDefaults = true;
        loadValues(SettingsValues{});
    });

    auto* footer = new QHBoxLayout;
    footer->setContentsMargins(0, 0, Theme::tokens().pad * 2, Theme::tokens().pad * 2);
    footer->addWidget(hint, 1);
    footer->addWidget(buttons);
    root->addLayout(footer);

    reload();
}

void SettingsDialog::buildPage(const QList<RowSpec>& specs, const QString& title,
                              const QString& subtitle) {
    QVBoxLayout* body = nullptr;
    QWidget* page = makePage(title, subtitle, &body);
    QString section;
    for (const RowSpec& spec : specs) {
        if (QString::fromLatin1(spec.section) != section) {
            section = QString::fromLatin1(spec.section);
            // sectionHeader() puts its own spacing into the body layout, so the
            // heading does not need a margin of its own on top of that.
            auto* heading = sectionHeader(section, page);
            body->addWidget(heading);
        }
        auto* row = new SettingsRow(tr(spec.title), tr(spec.description), page, spec.desc);
        QWidget* control = spec.make(row);
        row->setControl(control);
        m_controls.insert(QLatin1String(spec.id), control);
        m_writers.insert(QLatin1String(spec.id), spec.write);
        body->addWidget(row);
    }
    body->addStretch(1);
    m_pages->addWidget(page);
    m_nav->addItem(title);
}

void SettingsDialog::buildBehaviorPage() {
    const SettingsValues& v = Settings::values();
    const QList<RowSpec> specs = {
        {"Appearance", "themePreference", "Theme preference",
         "System follows the desktop's light or dark setting. Light and Dark pin "
         "WPaint to one theme regardless of the system setting.",
         Desc::Tooltip,
         [](SettingsRow* r) {
             auto* combo = new FluentCombo(r);
             combo->setMaximumWidth(Theme::tokens().settingsControlW);
             combo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
             combo->addItems({QObject::tr("Use System Theme"),
                              QObject::tr("Light Mode"),
                              QObject::tr("Dark Mode")});
             return combo;
         },
         [](SettingsValues& out, QWidget* w) {
             out.themePreference = static_cast<QComboBox*>(w)->currentIndex();
         }},
        {"Canvas", "antialias", "Antialias the canvas",
         "Blend pixels as the document is scaled, so magnified edges stay smooth "
         "instead of blocky. Shapes and text keep their own smooth edges either "
         "way, and saved files are never affected.",
         Desc::Tooltip,
         [](SettingsRow* r) { return makeSwitch(r); },
         [](SettingsValues& out, QWidget* w) {
             out.antialiasCanvas = static_cast<FluentSwitch*>(w)->isChecked();
         }},
        {"Canvas", "crispAbove100", "Fall back to hard pixels above 100%",
         "Once you have magnified past actual size, show every document pixel as a "
         "solid block. Useful when you are editing pixel art, and it overrides the "
         "antialiasing above while it is on.",
         Desc::Tooltip,
         [](SettingsRow* r) { return makeSwitch(r); },
         [](SettingsValues& out, QWidget* w) {
             out.crispPixelsWhenMagnified = static_cast<FluentSwitch*>(w)->isChecked();
         }},
        {"Canvas", "boundaryHandles", "Show resize handles on the canvas edge",
         "Draw the eight grab handles just outside the document, so the canvas can "
         "be dragged to a new size. Turning this off hides them; it does not change "
         "how a resize behaves once you start one.",
         Desc::Tooltip,
         [](SettingsRow* r) { return makeSwitch(r); },
         [](SettingsValues& out, QWidget* w) {
             out.showBoundaryHandles = static_cast<FluentSwitch*>(w)->isChecked();
         }},
        {"Layers", "newFoldersFolded", "Start a new group folded",
         "A group of nine layers arriving as nine expanded rows has not tidied "
         "anything. With this on, a new group opens collapsed and you expand it "
         "when you want it.",
         Desc::Tooltip,
         [](SettingsRow* r) { return makeSwitch(r); },
         [](SettingsValues& out, QWidget* w) {
             out.newFoldersFolded = static_cast<FluentSwitch*>(w)->isChecked();
         }},
        {"Layers", "newLayerPlacement", "Put a new layer",
         "Above All Layers and Below All Layers ignore what is selected and use the "
         "top or the bottom of the document. Above Selected and Below Selected put "
         "the new layer directly above or below the layer you have selected, which is "
         "what a second or third layer almost always wants.",
         Desc::Tooltip,
         [](SettingsRow* r) {
             auto* combo = new FluentCombo(r);
             combo->setMaximumWidth(Theme::tokens().settingsControlW);
             combo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
             combo->addItems({QObject::tr("Above All Layers"),
                              QObject::tr("Above Selected"),
                              QObject::tr("Below Selected"),
                              QObject::tr("Below All Layers")});
             return combo;
         },
         [](SettingsValues& out, QWidget* w) {
             out.newLayerPlacement = static_cast<NewLayerPlacement>(
                 static_cast<QComboBox*>(w)->currentIndex());
         }},
        {"Layers", "newLayersStayInGroup", "Keep a new layer in the group it belongs to",
         "Only for the two placements that would otherwise drop the layer out of the "
         "group you are working in. Above All Layers then puts it at the top of that "
         "group and Below All Layers at the bottom, instead of at the top or the "
         "bottom of the whole document.",
         Desc::Tooltip,
         [](SettingsRow* r) { return makeSwitch(r); },
         [](SettingsValues& out, QWidget* w) {
             out.newLayersStayInGroup = static_cast<FluentSwitch*>(w)->isChecked();
         }},
        {"Tools", "smoothShapes", "Smooth the outlines of shapes you draw",
         "Blend the edge of a rectangle, line or arrow into the pixels around it. "
         "Turn it off to keep every shape perfectly hard-edged.",
         Desc::Tooltip,
         [](SettingsRow* r) { return makeSwitch(r); },
         [](SettingsValues& out, QWidget* w) {
             out.smoothShapes = static_cast<FluentSwitch*>(w)->isChecked();
         }},
        {"Tools", "smoothText", "Smooth the edges of text you place",
         "Blend text into the canvas as it is drawn. Turning it off is the same "
         "choice pixel artists make for type.",
         Desc::Tooltip,
         [](SettingsRow* r) { return makeSwitch(r); },
         [](SettingsValues& out, QWidget* w) {
             out.smoothText = static_cast<FluentSwitch*>(w)->isChecked();
         }},
        {"Tools", "spaceWheel", "Let Space and the mouse wheel change the brush size",
         "Hold Space and scroll to make the brush bigger or smaller without leaving "
         "the canvas. With this off, Space and the wheel scroll the document as "
         "usual.",
         Desc::Tooltip,
         [](SettingsRow* r) { return makeSwitch(r); },
         [](SettingsValues& out, QWidget* w) {
             out.spaceWheelBrushSize = static_cast<FluentSwitch*>(w)->isChecked();
         }},
        {"Tools", "thumbnailQuality", "Scale the layer thumbnails smoothly",
         "Fast keeps each thumbnail pixel a hard block, which is what you want when "
         "you are judging pixel art. Smooth blends them instead.",
         Desc::Tooltip,
         [](SettingsRow* r) {
             auto* combo = new FluentCombo(r);
             // The item text is a sentence, and a combo sized to its widest item
             // would stretch the row across the page.
             combo->setMaximumWidth(Theme::tokens().settingsControlW);
             combo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
             combo->addItems({QObject::tr("Fast — keep the pixels square"),
                              QObject::tr("Smooth — blend the pixels")});
             return combo;
         },
         [](SettingsValues& out, QWidget* w) {
             out.thumbnailQuality = static_cast<QComboBox*>(w)->currentIndex();
         }},
        {"History and files", "undoLimit", "Limit how many steps you can undo",
         "Once the history is full, the oldest step is dropped. Zero keeps "
         "everything, which is fine for an image of a reasonable size.",
         Desc::Tooltip,
         [](SettingsRow* r) {
             auto* spin = new QSpinBox(r);
             spin->setRange(0, 10000);
             spin->setSingleStep(10);
             spin->setSpecialValueText(QObject::tr("Unlimited"));
             return spin;
         },
         [](SettingsValues& out, QWidget* w) {
             out.undoLimit = static_cast<QSpinBox*>(w)->value();
         }},
        {"History and files", "confirmDiscard",
         "Ask before discarding unsaved changes",
         "When you open, close or start a new image with edits you have not saved, "
         "WPaint offers to save them first. Turning this off discards them silently.",
         Desc::Tooltip,
         [](SettingsRow* r) { return makeSwitch(r); },
         [](SettingsValues& out, QWidget* w) {
             out.confirmDiscard = static_cast<FluentSwitch*>(w)->isChecked();
         }},
        {"History and files", "fileDropAction",
         "Dropping an image on a canvas you have not drawn on",
         "A new image with nothing on it is not worth a question, so the "
         "preference decides: open the dropped file as the image, or drop it "
         "onto the canvas that is already there. Once you have drawn on the "
         "canvas, WPaint asks instead.",
         Desc::Tooltip,
         [](SettingsRow* r) {
             auto* combo = new FluentCombo(r);
             combo->setMaximumWidth(Theme::tokens().settingsControlW);
             combo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
             combo->addItems({QObject::tr("Open it as a new image"),
                              QObject::tr("Place it on the canvas")});
             return combo;
         },
         [](SettingsValues& out, QWidget* w) {
             out.fileDropAction = static_cast<FileDropAction>(
                 static_cast<QComboBox*>(w)->currentIndex());
         }},
    };
    buildPage(specs, tr("Behavior"),
              tr("How the editor responds while you work. None of these change what "
                 "gets saved."));
    // Seeded after the page is built so the wiring above stays a list of prose.
    static_cast<FluentSwitch*>(m_controls.value("antialias"))->setChecked(v.antialiasCanvas);
    static_cast<FluentSwitch*>(m_controls.value("crispAbove100"))
        ->setChecked(v.crispPixelsWhenMagnified);
    static_cast<FluentSwitch*>(m_controls.value("boundaryHandles"))
        ->setChecked(v.showBoundaryHandles);
    static_cast<FluentSwitch*>(m_controls.value("smoothShapes"))->setChecked(v.smoothShapes);
    static_cast<FluentSwitch*>(m_controls.value("smoothText"))->setChecked(v.smoothText);
    static_cast<FluentSwitch*>(m_controls.value("spaceWheel"))
        ->setChecked(v.spaceWheelBrushSize);
    static_cast<FluentSwitch*>(m_controls.value("confirmDiscard"))
        ->setChecked(v.confirmDiscard);
    static_cast<QComboBox*>(m_controls.value("fileDropAction"))
        ->setCurrentIndex(static_cast<int>(v.fileDropAction));
    static_cast<QComboBox*>(m_controls.value("newLayerPlacement"))
        ->setCurrentIndex(static_cast<int>(v.newLayerPlacement));
    auto* stayInGroup = static_cast<FluentSwitch*>(m_controls.value("newLayersStayInGroup"));
    stayInGroup->setChecked(v.newLayersStayInGroup);
    // The two rows are one decision, and one of the four answers makes the other
    // meaningless: a layer placed above or below the *selected* layer is already
    // wherever it is relative to that layer's group, so there is no group for it
    // to stay in. Greyed rather than hidden, so the option is where the user
    // expects it when they go looking for it.
    auto* placement = static_cast<QComboBox*>(m_controls.value("newLayerPlacement"));
    const auto syncStayInGroup = [stayInGroup, placement] {
        const int at = placement->currentIndex();
        const bool meaningful = at == static_cast<int>(NewLayerPlacement::AboveAll) ||
                                at == static_cast<int>(NewLayerPlacement::BelowAll);
        stayInGroup->setEnabled(meaningful);
    };
    connect(placement, &QComboBox::currentIndexChanged, this, syncStayInGroup);
    syncStayInGroup();
    static_cast<QComboBox*>(m_controls.value("thumbnailQuality"))
        ->setCurrentIndex(v.thumbnailQuality);
    static_cast<QSpinBox*>(m_controls.value("undoLimit"))->setValue(v.undoLimit);
}

void SettingsDialog::buildDefaultsPage() {
    const SettingsValues& v = Settings::values();
    QStringList shapeNames;
    QList<int> shapeIds;
    for (const auto& s : ToolRegistry::specs()) {
        if (!s.inShapes) continue;
        shapeNames << s.name;
        shapeIds << static_cast<int>(s.id);
    }
    QStringList styleNames;
    for (ShapeStyle st : kShapeStyles)
        styleNames << shapeStyleName(st);
    QStringList brushNames;
    for (BrushStyle bs : kBrushStyles)
        brushNames << brushStyleName(bs);
    QStringList sizeNames = {tr("400 × 400 (square)"), tr("800 × 600"), tr("1280 × 720"),
                             tr("1920 × 1080"), tr("Keep the last size used")};
    QStringList paletteNames;
    QVector<QVector<QColor>> paletteSwatches;
    for (const auto& p : PalettePresets::all()) {
        paletteNames << p.name;
        paletteSwatches << p.colors;
    }
    paletteSwatches[PalettePresets::customIndex()] = Settings::paletteCustom();

    // Two swatches count as one control, so the row reads as one sentence.
    auto makeColorPair = [this](SettingsRow* row, const QString& tooltip) {
        auto* holder = new QWidget(row);
        auto* line = new QHBoxLayout(holder);
        line->setContentsMargins(0, 0, 0, 0);
        line->setSpacing(Theme::tokens().gap);
        for (const QString& which : {tr("Color 1"), tr("Color 2")}) {
            auto* swatch = new ColorSwatchButton(Qt::white, which, holder);
            swatch->setToolTip(tooltip);
            connect(swatch, &ColorSwatchButton::picked, swatch, [swatch, which] {
                const QColor chosen = QColorDialog::getColor(swatch->color(), swatch, which);
                if (chosen.isValid())
                    swatch->setColor(chosen);
            });
            line->addWidget(swatch);
        }
        return holder;
    };
    auto makeSingleSwatch = [this](SettingsRow* row, const QString& tooltip) {
        auto* swatch = new ColorSwatchButton(Qt::white, tooltip, row);
        swatch->setToolTip(tooltip);
        connect(swatch, &ColorSwatchButton::picked, swatch, [swatch, tooltip] {
            const QColor chosen = QColorDialog::getColor(swatch->color(), swatch, tooltip);
            if (chosen.isValid())
                swatch->setColor(chosen);
        });
        return swatch;
    };
    // A row's control is either a swatch or a box of them, and the writer should
    // not have to care which.
    auto swatchOf = [](QWidget* host, int index) -> ColorSwatchButton* {
        return colorSwatchOf(host, index);
    };

    const QList<RowSpec> specs = {
        {"The shape tool", "shape", "Start with this shape",
         "The shape the gallery opens on when a new image is created. Stored as the "
         "shape itself rather than its position, so reordering the gallery cannot "
         "silently repoint it.",
         Desc::Tooltip,
         [shapeNames](SettingsRow* r) {
             auto* combo = new FluentCombo(r);
             combo->setMaximumWidth(Theme::tokens().settingsControlW);
             combo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
             combo->addItems(shapeNames);
             return combo;
         },
         [shapeIds](SettingsValues& out, QWidget* w) {
             out.defaultShape = shapeIds.value(static_cast<QComboBox*>(w)->currentIndex(),
                                               static_cast<int>(ToolId::ShapeRect));
         }},
        {"The shape tool", "shapeStyle", "Start with this fill mode",
         "Outline draws the edge only, Fill fills the shape, and Outline and fill "
         "does both.",
         Desc::Tooltip,
         [styleNames](SettingsRow* r) {
             auto* combo = new FluentCombo(r);
             combo->setMaximumWidth(Theme::tokens().settingsControlW);
             combo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
             combo->addItems(styleNames);
             return combo;
         },
         [](SettingsValues& out, QWidget* w) {
             out.defaultShapeStyle = static_cast<QComboBox*>(w)->currentIndex();
         }},
        {"The brush", "brushStyle", "Start with this brush",
         "The brush style a new image begins with.",
         Desc::Tooltip,
         [brushNames](SettingsRow* r) {
             auto* combo = new FluentCombo(r);
             combo->setMaximumWidth(Theme::tokens().settingsControlW);
             combo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
             combo->addItems(brushNames);
             return combo;
         },
         [](SettingsValues& out, QWidget* w) {
             out.defaultBrushStyle = static_cast<QComboBox*>(w)->currentIndex();
         }},
        {"The brush", "brushSize", "Start with this brush size",
         "The thickness of the stroke the first time you draw in a new image.",
         Desc::Tooltip,
         [](SettingsRow* r) {
             auto* spin = new QSpinBox(r);
             spin->setRange(1, kMaxBrushSize);
             return spin;
         },
         [](SettingsValues& out, QWidget* w) {
             out.defaultBrushSize = static_cast<QSpinBox*>(w)->value();
         }},
        {"Colors", "colorPair", "Start with these two colors",
         "Color 1 is what you draw with, color 2 is what right-click draws with, "
         "and the pair swaps when you press X.",
         Desc::Tooltip,
         [makeColorPair](SettingsRow* r) {
             return makeColorPair(r, r->toolTip().isEmpty() ? QString() : r->toolTip());
         },
         [swatchOf](SettingsValues& out, QWidget* w) {
             if (auto* a = swatchOf(w, 0)) out.defaultPrimary = a->color();
             if (auto* b = swatchOf(w, 1)) out.defaultSecondary = b->color();
         }},
        {"Colors", "background", "Start with this background",
         "The bottom layer of a new image. Transparent is available from the colour "
         "editor.",
         Desc::Inline,
         [makeSingleSwatch](SettingsRow* r) {
             return makeSingleSwatch(r, r->toolTip().isEmpty() ? QString() : r->toolTip());
         },
         [swatchOf](SettingsValues& out, QWidget* w) {
             if (auto* swatch = swatchOf(w, 0)) out.defaultBackground = swatch->color();
         }},
        {"Colors", "palette", "Change the palette of swatches",
         "",
         Desc::Inline,
         [paletteNames, paletteSwatches](SettingsRow* r) {
             auto* combo = new PalettePresetCombo(r);
             combo->setMaximumWidth(Theme::tokens().settingsPaletteW);
             combo->setPresets(paletteNames, paletteSwatches);
             auto* editor = new PaletteEditor(r);
             editor->hide();
             // The editor only exists once Custom is picked: there is nothing to
             // edit otherwise, and a row of twenty blanks on every visit would be
             // noise.
             connect(combo, &QComboBox::currentIndexChanged, editor,
                     [editor](int at) {
                         editor->setVisible(at == PalettePresets::customIndex());
                     });
             combo->setCurrentIndex(PalettePresets::customIndex());
             editor->setVisible(combo->currentIndex() == PalettePresets::customIndex());
             r->addContent(editor);
             return combo;
         },
         [](SettingsValues& out, QWidget* w) {
             out.palettePreset = static_cast<PalettePresetCombo*>(w)->selected();
             if (auto* editor = w->parentWidget()->findChild<PaletteEditor*>())
                 out.paletteCustom = editor->colors();
         }},
        {"The document", "canvasSize", "Start new images at this size",
         "The width and height of a new image. The size can still be changed from the "
         "Resize and rotate dialog afterwards.",
         Desc::Tooltip,
         [sizeNames](SettingsRow* r) {
             auto* combo = new FluentCombo(r);
             combo->setMaximumWidth(Theme::tokens().settingsControlW);
             combo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
             combo->addItems(sizeNames);
             return combo;
         },
         [](SettingsValues& out, QWidget* w) {
             out.defaultCanvasSize =
                 kCanvasSizes.value(static_cast<QComboBox*>(w)->currentIndex());
         }},
    };
    buildPage(specs, tr("Defaults"),
              tr("What a new image starts as. Changing any of these does not touch the "
                 "document you have open."));

    // The stored shape is a ToolId and the combo's index is a gallery position;
    // they are not the same number.
    static_cast<QComboBox*>(m_controls.value("shape"))
        ->setCurrentIndex(shapeIds.indexOf(v.defaultShape));
    static_cast<QComboBox*>(m_controls.value("shapeStyle"))
        ->setCurrentIndex(v.defaultShapeStyle);
    static_cast<QComboBox*>(m_controls.value("brushStyle"))
        ->setCurrentIndex(v.defaultBrushStyle);
    static_cast<QSpinBox*>(m_controls.value("brushSize"))->setValue(v.defaultBrushSize);
    static_cast<QComboBox*>(m_controls.value("canvasSize"))
        ->setCurrentIndex(qMax(0, kCanvasSizes.indexOf(v.defaultCanvasSize)));
    static_cast<PalettePresetCombo*>(m_controls.value("palette"))
        ->setSelected(v.palettePreset);
    // Swatches and the editor live under their row, so they are found rather
    // than held: the row owns them, and holding a second pointer to a widget's
    // child is how a stale one survives a page rebuild.
    if (auto* a = swatchOf(m_controls.value("colorPair"), 0))
        a->setColor(v.defaultPrimary);
    if (auto* b = swatchOf(m_controls.value("colorPair"), 1))
        b->setColor(v.defaultSecondary);
    if (auto* bg = swatchOf(m_controls.value("background"), 0))
        bg->setColor(v.defaultBackground);
    if (auto* paletteRow = m_controls.value("palette")) {
        if (auto* editor = paletteRow->parentWidget()->findChild<PaletteEditor*>()) {
            editor->setColors(v.paletteCustom);
            editor->setVisible(static_cast<PalettePresetCombo*>(paletteRow)->selected() ==
                               PalettePresets::customIndex());
        }
    }
}

void SettingsDialog::buildAgentsPage() {
    QVBoxLayout* body = nullptr;
    QWidget* page = makePage(tr("Agents"),
                             tr("Install or export the portable WPaint skill for AI coding agents. "
                                "Installing writes only skill files into the selected agent's skills folder; "
                                "MCP registration is opt-in."),
                             &body);
    const auto& t = Theme::tokens();

    body->addWidget(sectionHeader(tr("Install the skill"), page));

    auto* targetRow = new QWidget(page);
    auto* targetLayout = new QHBoxLayout(targetRow);
    targetLayout->setContentsMargins(0, 0, 0, 0);
    targetLayout->setSpacing(t.gap * 2);
    auto* targetLabel = new QLabel(tr("Agent"), targetRow);
    targetLabel->setObjectName("SettingsRowTitle");
    auto* targetCombo = new FluentCombo(targetRow);
    targetCombo->setMaximumWidth(t.settingsControlW);
    const QList<Skill::Target> targets = Skill::targets();
    for (const Skill::Target& target : targets)
        targetCombo->addItem(target.label);
    int initialTarget = 0;
    for (int i = 0; i < targets.size(); ++i) {
        if (targets.at(i).id == QLatin1String("opencode")) {
            initialTarget = i;
            break;
        }
    }
    targetCombo->setCurrentIndex(initialTarget);
    auto* scopeLabel = new QLabel(tr("Scope"), targetRow);
    scopeLabel->setObjectName("SettingsRowTitle");
    auto* scopeCombo = new FluentCombo(targetRow);
    scopeCombo->setMaximumWidth(t.settingsControlW);
    scopeCombo->addItems({tr("This computer (user)"), tr("This project")});
    targetLayout->addWidget(targetLabel);
    targetLayout->addWidget(targetCombo);
    targetLayout->addSpacing(t.gap * 2);
    targetLayout->addWidget(scopeLabel);
    targetLayout->addWidget(scopeCombo);
    targetLayout->addStretch(1);
    body->addWidget(targetRow);

    auto* pathLabel = new QLabel(page);
    pathLabel->setObjectName("SettingsKeyValue");
    pathLabel->setWordWrap(true);
    pathLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    body->addWidget(pathLabel);

    auto* actionRow = new QWidget(page);
    auto* actionLayout = new QHBoxLayout(actionRow);
    actionLayout->setContentsMargins(0, t.gap, 0, 0);
    actionLayout->setSpacing(t.gap * 2);
    auto* installButton = new QPushButton(tr("Install skill"), actionRow);
    installButton->setAutoDefault(false);
    auto* overwriteBox = new QCheckBox(tr("Replace existing files"), actionRow);
    auto* registerBox = new QCheckBox(tr("Also register the WPaint MCP server (opt-in)"), actionRow);
    actionLayout->addWidget(installButton);
    actionLayout->addWidget(overwriteBox);
    actionLayout->addWidget(registerBox);
    actionLayout->addStretch(1);
    body->addWidget(actionRow);

    auto* mcpLabel = new QLabel(page);
    mcpLabel->setObjectName("SettingsKeyValue");
    mcpLabel->setWordWrap(true);
    mcpLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    body->addWidget(mcpLabel);

    body->addWidget(sectionHeader(tr("Export for another machine"), page));
    auto* exportHint = new QLabel(
        tr("Export creates wpaint/SKILL.md and wpaint/references/ in a folder you choose. "
           "Copy that wpaint folder into the agent's skills directory on another computer."),
        page);
    exportHint->setObjectName("SettingsRowDesc");
    exportHint->setWordWrap(true);
    body->addWidget(exportHint);

    auto* exportRow = new QWidget(page);
    auto* exportLayout = new QHBoxLayout(exportRow);
    exportLayout->setContentsMargins(0, t.gap, 0, 0);
    exportLayout->setSpacing(t.gap * 2);
    auto* exportBundleButton = new QPushButton(tr("Export skill folder…"), exportRow);
    exportBundleButton->setAutoDefault(false);
    auto* exportFileButton = new QPushButton(tr("Export SKILL.md…"), exportRow);
    exportFileButton->setAutoDefault(false);
    exportLayout->addWidget(exportBundleButton);
    exportLayout->addWidget(exportFileButton);
    exportLayout->addStretch(1);
    body->addWidget(exportRow);

    auto* statusLabel = new QLabel(page);
    statusLabel->setObjectName("SettingsKeyValue");
    statusLabel->setWordWrap(true);
    statusLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    body->addWidget(statusLabel);

    body->addStretch(1);
    m_pages->addWidget(page);
    m_nav->addItem(tr("Agents"));

    const QString home = Skill::defaultHome();
    const QString projectDir = QDir::currentPath();
    auto currentTarget = [targets, targetCombo]() -> Skill::Target {
        const int idx = targetCombo->currentIndex();
        if (idx >= 0 && idx < targets.size()) return targets.at(idx);
        return Skill::Target();
    };
    auto currentProject = [scopeCombo]() {
        return scopeCombo->currentIndex() == 1;
    };
    auto updateInfo = [=]() {
        const Skill::Target target = currentTarget();
        const bool project = currentProject();
        const QString dir = Skill::resolveTargetDir(target.id, project, home, projectDir);
        pathLabel->setText(tr("Skill folder: %1").arg(QDir::toNativeSeparators(dir)));
        const bool mcp = Skill::mcpRegistrationSupported(target.id);
        registerBox->setEnabled(mcp);
        registerBox->setToolTip(mcp
            ? tr("Add a wpaint server entry to this agent's configuration file. "
                 "Existing configuration is backed up first.")
            : tr("Automatic MCP registration is available for OpenCode, Claude Code, Cursor, "
                 "Gemini CLI, and Codex. Configure %1 manually.").arg(target.label));
        if (!mcp)
            registerBox->setChecked(false);
        mcpLabel->setText(tr("MCP server executable: %1")
                              .arg(QDir::toNativeSeparators(Skill::defaultMcpBinary())));
    };
    connect(targetCombo, &QComboBox::currentIndexChanged, this, [updateInfo](int) { updateInfo(); });
    connect(scopeCombo, &QComboBox::currentIndexChanged, this, [updateInfo](int) { updateInfo(); });
    updateInfo();

    auto report = [statusLabel](const QStringList& lines) {
        QStringList native;
        for (const QString& line : lines)
            native << QDir::toNativeSeparators(line);
        statusLabel->setText(native.join(QLatin1Char('\n')));
    };

    connect(installButton, &QPushButton::clicked, this,
            [=]() {
                const Skill::Target target = currentTarget();
                if (target.id.isEmpty()) return;
                const bool project = currentProject();
                QStringList written;
                QString error;
                if (!Skill::installSkill(target.id, project, home, projectDir,
                                         overwriteBox->isChecked(), written, error)) {
                    report({tr("Could not install the skill: %1").arg(error)});
                    return;
                }
                QStringList lines;
                for (const QString& path : written)
                    lines << tr("Installed %1").arg(path);
                if (registerBox->isEnabled() && registerBox->isChecked()) {
                    QStringList configs;
                    if (!Skill::registerMcp(target.id, project, home, projectDir,
                                            Skill::defaultMcpBinary(), QString(), configs, error)) {
                        lines << tr("Skill installed, but MCP registration failed: %1").arg(error);
                    } else {
                        for (const QString& path : configs)
                            lines << tr("Updated MCP configuration %1").arg(path);
                    }
                }
                report(lines);
            });

    connect(exportBundleButton, &QPushButton::clicked, this,
            [=]() {
                const QString dir = QFileDialog::getExistingDirectory(
                    this, tr("Export WPaint skill folder"));
                if (dir.isEmpty()) return;
                QStringList written;
                QString error;
                if (!Skill::exportSkill(dir, false, overwriteBox->isChecked(), written, error)) {
                    report({tr("Could not export the skill: %1").arg(error)});
                    return;
                }
                QStringList lines;
                for (const QString& path : written)
                    lines << tr("Exported %1").arg(path);
                report(lines);
            });

    connect(exportFileButton, &QPushButton::clicked, this,
            [=]() {
                const QString path = QFileDialog::getSaveFileName(
                    this, tr("Export WPaint SKILL.md"), QStringLiteral("SKILL.md"),
                    tr("Markdown (*.md)"));
                if (path.isEmpty()) return;
                QStringList written;
                QString error;
                if (!Skill::exportSkill(path, true, overwriteBox->isChecked(), written, error)) {
                    report({tr("Could not export the skill: %1").arg(error)});
                    return;
                }
                report({tr("Exported %1").arg(written.value(0))});
            });
}

void SettingsDialog::buildShortcutsPage() {
    m_shortcuts = new SettingsPage;
    m_pages->addWidget(m_shortcuts);
    m_nav->addItem(tr("Shortcuts"));
}

void SettingsDialog::buildAboutPage() {
    QVBoxLayout* body = nullptr;
    QWidget* w = makePage(tr("About"), QString(), &body);
    auto* blurb = new QLabel(
        tr("WPaint is a layered image editor that borrows its layout from Windows 11 "
           "Paint: grouped toolbars, a layers rail and a size strip, with the document "
           "as a stack of images rather than a single flattened bitmap."),
        w);
    blurb->setObjectName("SettingsAboutBlurb");
    blurb->setWordWrap(true);
    body->addWidget(blurb);

    body->addWidget(sectionHeader(tr("Version"), w));
    for (const QString& line :
         {tr("WPaint %1").arg(QLatin1String(WP_VERSION)),
          tr("Built with Qt %1").arg(QLatin1String(qVersion()))}) {
        auto* value = new QLabel(line, w);
        value->setObjectName("SettingsKeyValue");
        body->addWidget(value);
    }
    body->addStretch(1);
    m_pages->addWidget(w);
    m_nav->addItem(tr("About"));
}

void SettingsDialog::reload() {
    m_restoreDefaults = false;
    loadValues(Settings::values());
}

void SettingsDialog::loadValues(const SettingsValues& v) {
    auto sw = [this](const char* id) {
        return static_cast<FluentSwitch*>(m_controls.value(QLatin1String(id)));
    };
    auto combo = [this](const char* id) {
        return static_cast<QComboBox*>(m_controls.value(QLatin1String(id)));
    };
    auto spin = [this](const char* id) {
        return static_cast<QSpinBox*>(m_controls.value(QLatin1String(id)));
    };
    sw("antialias")->setChecked(v.antialiasCanvas);
    sw("crispAbove100")->setChecked(v.crispPixelsWhenMagnified);
    sw("boundaryHandles")->setChecked(v.showBoundaryHandles);
    sw("newFoldersFolded")->setChecked(v.newFoldersFolded);
    sw("smoothShapes")->setChecked(v.smoothShapes);
    sw("smoothText")->setChecked(v.smoothText);
    sw("spaceWheel")->setChecked(v.spaceWheelBrushSize);
    sw("confirmDiscard")->setChecked(v.confirmDiscard);
    sw("newLayersStayInGroup")->setChecked(v.newLayersStayInGroup);
    if (auto* theme = combo("themePreference"))
        theme->setCurrentIndex(qBound(0, v.themePreference, 2));
    combo("fileDropAction")->setCurrentIndex(static_cast<int>(v.fileDropAction));
    combo("newLayerPlacement")->setCurrentIndex(static_cast<int>(v.newLayerPlacement));
    combo("thumbnailQuality")->setCurrentIndex(v.thumbnailQuality);
    spin("undoLimit")->setValue(v.undoLimit);

    QList<int> shapeIds;
    for (const auto& s : ToolRegistry::specs())
        if (s.inShapes)
            shapeIds << static_cast<int>(s.id);
    int shapeIndex = shapeIds.indexOf(v.defaultShape);
    if (shapeIndex < 0)
        shapeIndex = shapeIds.indexOf(static_cast<int>(ToolId::ShapeRect));
    combo("shape")->setCurrentIndex(qMax(0, shapeIndex));
    combo("shapeStyle")->setCurrentIndex(qBound(0, v.defaultShapeStyle, 2));
    combo("brushStyle")->setCurrentIndex(qBound(0, v.defaultBrushStyle, 3));
    spin("brushSize")->setValue(v.defaultBrushSize);
    combo("canvasSize")->setCurrentIndex(qMax(0, kCanvasSizes.indexOf(v.defaultCanvasSize)));

    if (auto* a = colorSwatchOf(m_controls.value("colorPair"), 0))
        a->setColor(v.defaultPrimary);
    if (auto* b = colorSwatchOf(m_controls.value("colorPair"), 1))
        b->setColor(v.defaultSecondary);
    if (auto* bg = colorSwatchOf(m_controls.value("background"), 0))
        bg->setColor(v.defaultBackground);
    if (auto* paletteRow = m_controls.value("palette")) {
        auto* pc = static_cast<PalettePresetCombo*>(paletteRow);
        QStringList names;
        QVector<QVector<QColor>> swatches;
        for (int i = 0; i < pc->count(); ++i) {
            names << pc->itemText(i);
            swatches << pc->itemData(i, Qt::UserRole + 1).value<QVector<QColor>>();
        }
        if (PalettePresets::customIndex() >= 0 &&
            PalettePresets::customIndex() < swatches.size())
            swatches[PalettePresets::customIndex()] = v.paletteCustom;
        pc->setPresets(names, swatches);
        pc->setSelected(v.palettePreset);
        if (auto* editor = paletteRow->parentWidget()->findChild<PaletteEditor*>()) {
            editor->setColors(v.paletteCustom);
            editor->setVisible(pc->selected() == PalettePresets::customIndex());
        }
    }
    if (auto* placement = combo("newLayerPlacement")) {
        if (auto* stay = sw("newLayersStayInGroup")) {
            const int at = placement->currentIndex();
            stay->setEnabled(at == static_cast<int>(NewLayerPlacement::AboveAll) ||
                             at == static_cast<int>(NewLayerPlacement::BelowAll));
        }
    }
    m_shortcuts->loadOverrides(v.shortcuts);
}
