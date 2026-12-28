#include "Theme.h"

#include <QAbstractButton>
#include <QApplication>
#include <QCoreApplication>
#include <QEvent>
#include <QFile>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QHash>
#include <QMap>
#include <QMenu>
#include <QPainter>
#include <QPalette>
#include <QStyleHints>
#include <QSvgRenderer>

#include <utility>

namespace Theme {

static Mode g_mode = Mode::Light;
static Pref g_pref = Pref::System;
// A list, not a single callback: the rail and the shell both want to hear about
// a mode flip, and with one slot the second registration silently replaced the
// first. Which is not a problem with one window, and becomes one with two.
static QList<ModeChangedCallback> g_modeChanged;
static QHash<QString, QIcon> g_iconCache;

static Tokens makeLight() {
    Tokens t;
    t.window = QColor("#F3F3F3");
    t.workspace = QColor("#EAEAEA");
    t.surface = QColor("#FAFAFA");
    t.surfaceAlt = QColor("#F0F0F0");
    t.surfaceHigh = QColor("#FFFFFF");
    t.control = QColor("#FFFFFF");
    t.controlHover = QColor("#F2F2F2");
    t.controlPressed = QColor("#E5E5E5");
    t.selectionFill = QColor("#DCE9F7");
    t.selectionHover = QColor("#C9DDF2");
    t.controlStroke = QColor("#E0E0E0");
    t.controlStrokeSecondary = QColor("#D0D0D0");
    t.divider = QColor("#E3E3E3");

    t.accent = QColor("#005FB8");
    t.accentHover = QColor("#0067C0");
    t.accentPressed = QColor("#004E97");
    t.danger = QColor("#C42B1C");

    t.textPrimary = QColor("#1B1B1B");
    t.textSecondary = QColor("#5E5E5E");
    t.textTertiary = QColor("#8A8A8A");
    t.textDisabled = QColor("#8F8F8F");
    t.textOnAccent = QColor("#FFFFFF");
    t.textOnAccentDisabled = QColor("#A6C4E0");
    t.icon = QColor("#3B3B3B");
    t.iconOnAccent = QColor("#FFFFFF");
    t.iconDisabled = QColor("#9B9B9B");
    t.iconOnAccentDisabled = QColor("#A6C4E0");
    t.focusRing = QColor("#005FB8");

    t.checkerLight = QColor("#FFFFFF");
    t.checkerDark = QColor("#D4D4D4");
    t.canvasBorder = QColor("#C8C8C8");
    t.handle = QColor("#FFFFFF");
    t.handleHover = QColor("#4CC2FF");
    t.handleOutline = QColor("#767676");
    t.selectionA = QColor("#000000");
    t.selectionB = QColor("#FFFFFF");
    t.panelShadow = QColor(0, 0, 0, 60);
    t.colorWellOutline = QColor(0, 0, 0, 70);
    t.colorWellOutlineStrong = QColor(0, 0, 0, 90);
    t.thumbnailDisabled = QColor(250, 250, 250, 175);

    t.fontFamily = "Inter";
    return t;
}

static Tokens makeDark() {
    Tokens t;
    t.window = QColor("#202020");
    t.workspace = QColor("#1B1B1B");
    t.surface = QColor("#272727");
    t.surfaceAlt = QColor("#222222");
    t.surfaceHigh = QColor("#2D2D2D");
    t.control = QColor("#2D2D2D");
    t.controlHover = QColor("#333333");
    t.controlPressed = QColor("#3D3D3D");
    t.selectionFill = QColor("#16405A");
    t.selectionHover = QColor("#1E5273");
    t.controlStroke = QColor("#3A3A3A");
    t.controlStrokeSecondary = QColor("#4A4A4A");
    t.divider = QColor("#383838");

    t.accent = QColor("#4CC2FF");
    t.accentHover = QColor("#5CC8FF");
    t.accentPressed = QColor("#3AB4E8");
    t.danger = QColor("#FF99A4");

    t.textPrimary = QColor("#FFFFFF");
    t.textSecondary = QColor("#C9C9C9");
    t.textTertiary = QColor("#8E8E8E");
    t.textDisabled = QColor("#7E7E7E");
    t.textOnAccent = QColor("#000000");
    t.textOnAccentDisabled = QColor("#2B5568");
    t.icon = QColor("#D0D0D0");
    t.iconOnAccent = QColor("#000000");
    t.iconDisabled = QColor("#7E7E7E");
    t.iconOnAccentDisabled = QColor("#2B5568");
    t.focusRing = QColor("#4CC2FF");

    t.checkerLight = QColor("#3C3C3C");
    t.checkerDark = QColor("#2A2A2A");
    t.canvasBorder = QColor("#555555");
    t.handle = QColor("#3A3A3A");
    t.handleHover = QColor("#4CC2FF");
    t.handleOutline = QColor("#9A9A9A");
    t.selectionA = QColor("#FFFFFF");
    t.selectionB = QColor("#000000");
    t.panelShadow = QColor(0, 0, 0, 110);
    t.colorWellOutline = QColor(0, 0, 0, 110);
    t.colorWellOutlineStrong = QColor(0, 0, 0, 130);
    t.thumbnailDisabled = QColor(39, 39, 39, 175);

    t.fontFamily = "Inter";
    return t;
}

static Mode resolveMode() {
    switch (g_pref) {
    case Pref::Dark:  return Mode::Dark;
    case Pref::Light: return Mode::Light;
    case Pref::System: break;
    }
    return systemMode();
}

const Tokens& tokens() {
    static Tokens light = makeLight();
    static Tokens dark = makeDark();
    return resolveMode() == Mode::Light ? light : dark;
}

Mode systemMode() {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    const Qt::ColorScheme cs = QGuiApplication::styleHints()->colorScheme();
    if (cs == Qt::ColorScheme::Dark) return Mode::Dark;
    if (cs == Qt::ColorScheme::Light) return Mode::Light;
#endif
    const QColor win = QApplication::palette().color(QPalette::Window);
    return win.lightness() < 128 ? Mode::Dark : Mode::Light;
}

Mode mode() { return resolveMode(); }

Pref preference() { return g_pref; }

static void applyStylesheet() {
    if (auto* app = qobject_cast<QApplication*>(QCoreApplication::instance()))
        app->setStyleSheet(stylesheet(tokens()));
}

// Re-apply on OS theme flips only while we follow the system.
static void applyMode();

class ThemeFilter : public QObject {
public:
    bool eventFilter(QObject* watched, QEvent* ev) override {
        if (ev->type() == QEvent::ApplicationPaletteChange &&
            g_pref == Pref::System)
            applyMode();
        return QObject::eventFilter(watched, ev);
    }
};

static void ensureSystemWatch() {
    static bool s_watching = false;
    if (s_watching) return;
    s_watching = true;
    if (QGuiApplication::instance()) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        QObject::connect(QGuiApplication::styleHints(),
                         &QStyleHints::colorSchemeChanged,
                         [](Qt::ColorScheme) {
                             if (g_pref == Pref::System) applyMode();
                         });
#endif
        static ThemeFilter* filter = new ThemeFilter;
        QApplication::instance()->installEventFilter(filter);
    }
}

void applyMode() {
    ensureSystemWatch();
    const Mode after = resolveMode();
    if (after == g_mode) return;
    g_mode = after;
    clearIconCache();
    applyStylesheet();
    // Every top-level widget, not just the active one: a mode flip is not about
    // focus, and a second window that is not focused is still a window.
    if (QApplication::instance())
        for (QWidget* w : QApplication::topLevelWidgets()) {
            reapplyIcons(w);
            w->update();
        }
    // A copy: a callback is allowed to register another one while it runs, and
    // walking the live list would be its own kind of trouble.
    const QList<ModeChangedCallback> callbacks = g_modeChanged;
    for (const ModeChangedCallback& cb : callbacks)
        if (cb)
            cb();
}

void setMode(Mode m) {
    setPreference(m == Mode::Dark ? Pref::Dark : Pref::Light);
}

void setPreference(Pref p) {
    if (p == g_pref) return;
    g_pref = p;
    applyMode();
}

void toggleMode() {
    setPreference(resolveMode() == Mode::Dark ? Pref::Light : Pref::Dark);
}

void setModeChangedCallback(ModeChangedCallback cb) { g_modeChanged.append(std::move(cb)); }

void init() {
    ensureSystemWatch();
    g_mode = resolveMode();
    clearIconCache();
    applyStylesheet();
}

// ---------------------------------------------------------------- QSS -----

static QString c(const QColor& col) { return col.name(); }

QString stylesheet(const Tokens& t) {
    const QString radiusSm = QString::number(t.radiusSm);
    const QString radiusMd = QString::number(t.radiusMd);
    const QString radiusLg = QString::number(t.radiusLg);
    const QString font = t.fontFamily;

    const QString qss = QStringLiteral(R"QSS(
* { font-family: "%1"; font-size: %2px; color: %3; outline: none; }

/* ---- Menu bar ---- */
QMenuBar {
    background: %4; border-bottom: 1px solid %5; padding: 2px 4px;
}
QMenuBar::item { background: transparent; padding: 5px 9px; border-radius: %6; }
QMenuBar::item:selected { background: %7; }
QMenuBar::item:pressed { background: %8; }
QMenu {
    background: %9; border: 1px solid %5; border-radius: %6;
    padding: 4px 4px %27px;
}
QMenu::item {
    padding: 5px %32px 5px %34px; border-radius: %6; margin: 1px 3px;
    background: transparent;
}
/* A menu whose actions are all text has no icon column, so it does not get one:
   the gutter is there to hold a glyph, and an empty one reads as a missing icon
   rather than as breathing room. Theme::noteMenuIcons() keeps this honest. */
QMenu[wpIcons="0"]::item { padding-left: %33px; }
QMenu::item:selected { background: %7; }
QMenu::item:disabled { color: %10; }
QMenu::separator { height: 1px; background: %5; margin: 4px 8px; }
QMenu::indicator { width: 14px; height: 14px; }

/* ---- Toolbar ---- */
#AppToolbar {
    background: %4; border-bottom: 1px solid %5;
}
#ClusterCaption {
    color: %11; font-size: %12px; padding-top: 1px;
}
#ToolbarDivider {
    background: %5; max-width: 1px; min-width: 1px;
    margin: 6px 3px;
}

/* ---- Tool buttons ---- */
QToolButton {
    background: transparent; border: 1px solid transparent; border-radius: %6;
    padding: 2px; margin: 0;
    min-width: %13px; min-height: %13px;
}
QToolButton:hover { background: %7; border-color: transparent; }
QToolButton:pressed { background: %8; }
QToolButton:checked { background: %14; border-color: %14; }
QToolButton:checked:hover { background: %15; }
QToolButton:disabled { background: %16; }
QToolButton[wpFlat="1"] { min-width: 0px; min-height: 0px; padding: 3px 4px; }
QToolButton[wpBig="1"] { min-width: %26px; min-height: %26px; }
/* A split button highlights only the piece under the pointer, so the generic
   whole-button hover has to get out of its way. A split button that is also
   active stays fully accent -- hover then only tints the hovered piece. */
QToolButton[wpSplit="1"]:hover { background: transparent; border-color: transparent; }
QToolButton[wpSplit="1"]:checked { background: %14; border-color: %14; }
QToolButton[wpSplit="1"]:checked:hover { background: %14; border-color: %14; }
/* The gallery caret is painted by PopupButton with the marker-tinted
   chevron-down glyph; a QSS sub-control has no cross-axis room and
   squashed it into a 14x5 bar. */
QToolButton#MenuButtonPopup::menu-indicator { image: none; width: 0; height: 0; }
QToolButton::menu-indicator { image: none; width: 0; height: 0; }

/* Drop-down arrow for menu-button popups drawn by Qt itself */
QToolButton::menu-arrow { image: none; }

/* ---- Push buttons ---- */
QPushButton {
    background: %9; border: 1px solid %17; border-radius: %6;
    padding: 6px 14px; min-height: 18px;
}
QPushButton:hover { background: %7; }
QPushButton:pressed { background: %8; }
QPushButton:default { background: %14; border-color: %14; color: %18; }
QPushButton:default:hover { background: %15; border-color: %15; }
QPushButton:disabled { background: %16; color: %10; border-color: %19; }

/* ---- Inputs ---- */
QLineEdit, QSpinBox, QComboBox, QTextEdit {
    background: %9; border: 1px solid %17; border-radius: %6; padding: 4px 6px;
    selection-background-color: %14; selection-color: %18;
}
QLineEdit:focus, QSpinBox:focus, QComboBox:focus, QTextEdit:focus {
    border-color: %14;
}
QComboBox::drop-down { border: none; width: 22px; }
/* FluentCombo paints its own chevron, tinted like every other glyph. The
   CSS-border triangle this replaces is not implemented by Qt's style sheet
   engine and rendered as a small square. */
QComboBox::down-arrow, #FluentCombo::down-arrow { image: none; width: 0; height: 0; }
QComboBox QAbstractItemView {
    background: %9; border: 1px solid %5; border-radius: %6;
    selection-background-color: %7; selection-color: %3;
    outline: none; padding: 2px;
}
QSpinBox::up-button, QSpinBox::down-button { width: 16px; border: none; background: transparent; }

/* ---- Checkbox / radio ---- */
QCheckBox::indicator, QRadioButton::indicator {
    width: 16px; height: 16px; border-radius: %6;
    border: 1px solid %17; background: %9;
}
QCheckBox::indicator:checked, QRadioButton::indicator:checked {
    background: %14; border-color: %14;
}
QRadioButton::indicator { border-radius: 9px; }
QRadioButton::indicator:checked {
    background: %9; border: 5px solid %14;
}
QCheckBox::indicator:hover, QRadioButton::indicator:hover { border-color: %20; }

/* ---- Slider ---- */
QSlider::groove:vertical {
    width: 6px; background: %17; border-radius: 3px;
}
QSlider::handle:vertical {
    width: 16px; height: 16px; margin: -5px 0;
    background: %9; border: 1px solid %17; border-radius: 8px;
}
QSlider::handle:vertical:hover { background: %7; border-color: %20; }
QSlider::handle:vertical:pressed { background: %14; border-color: %14; }
QSlider::groove:horizontal { height: 6px; background: %17; border-radius: 3px; }
QSlider::handle:horizontal {
    width: 16px; height: 16px; margin: 0 -5px;
    background: %9; border: 1px solid %17; border-radius: 8px;
}
QSlider::handle:horizontal:hover { background: %7; border-color: %20; }
QSlider::handle:horizontal:pressed { background: %14; border-color: %14; }
QSlider::sub-page:horizontal { background: %14; border-radius: 3px; }
QSlider::add-page:horizontal { background: %17; border-radius: 3px; }
QSlider::sub-page:vertical { background: %14; border-radius: 3px; }
QSlider::add-page:vertical { background: %17; border-radius: 3px; }

/* ---- Dock / panels ---- */
QDockWidget { background: %4; color: %3; }
QDockWidget::title {
    background: %4; padding: 6px 8px; border-bottom: 1px solid %5;
    text-align: left; font-weight: 600;
}
QTabWidget::pane { border: none; background: %4; }
QTabBar::tab {
    background: %16; padding: 6px 14px; border: 1px solid %5;
    border-bottom: none; border-top-left-radius: %6; border-top-right-radius: %6;
}
QTabBar::tab:selected { background: %4; }

/* ---- Status bar ---- */
QStatusBar { background: %4; border-top: 1px solid %5; }
QStatusBar::item { border: none; }

/* ---- Scroll areas / scroll bars ---- */
QScrollArea { background: %21; border: none; }
QScrollArea > QWidget > QWidget { background: %21; }
QScrollBar:vertical {
    background: %4; width: 12px; margin: 0; border-left: 1px solid %5;
}
QScrollBar::handle:vertical {
    background: %22; min-height: 30px; border-radius: 5px; margin: 2px;
}
QScrollBar::handle:vertical:hover { background: %23; }
QScrollBar:horizontal { background: %4; height: 12px; margin: 0; }
QScrollBar::handle:horizontal {
    background: %22; min-width: 30px; border-radius: 5px; margin: 2px;
}
QScrollBar::handle:horizontal:hover { background: %23; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }

/* ---- Splitter ---- */
QSplitter::handle { background: %5; }

/* ---- List (layers) ---- */
QListWidget {
    background: %4; border: 1px solid %5; border-radius: %6;
    outline: none; padding: 2px;
}
QListWidget::item { border-radius: %6; padding: 3px; margin: 1px; }
QListWidget::item:selected { background: %14; color: %18; }
QListWidget::item:hover { background: %7; color: %3; }

/* ---- Tooltips ---- */
QToolTip {
    background: %9; color: %3; border: 1px solid %5;
    border-radius: %6; padding: 4px 7px; font-size: %12px;
}

/* ---- Dialogs ---- */
QDialog { background: %4; }
#DialogHeader { font-size: %24px; font-weight: 600; color: %3; }
#HintLabel { color: %11; }
/* A button that throws work away. The danger token had no consumer until the
   drop prompt, which is the one place in the app where a single click can lose a
   drawing. */
#DangerButton { color: %31; border-color: %31; background: transparent; }
#DangerButton:hover { background: %31; color: %18; }
#DangerButton:default { color: %31; border-color: %31; background: %31; }
#StatusDim { color: %11; }

/* ---- Panels ---- */
#PanelRoot { background: %4; }
#PanelHeader {
    background: %4; border-bottom: 1px solid %5;
    font-weight: 600; font-size: %25px;
}
#PanelRow { background: %4; }
#PanelRow:hover { background: %7; }
#PanelRow[wpActive="true"] { background: %16; }
#ColorWell { border-radius: %6; }
#StatusZoomLabel { min-width: 46px; color: %11; }
#SizeValue { color: %11; font-size: %12px; }
#CaptionMuted { color: %11; }

/* ---- Layers rail ---- */
#LayersPanel { background: %4; }
#LayersHeader {
    background: %4; border-bottom: 1px solid %5;
}
/* The layers dock carries its caption in a custom title-bar widget, so the
   stock QDockWidget title styling would double up. */
#LayersDock::title { background: %4; border: none; padding: 0; }
#LayersCount {
    color: %3; font-weight: 600; font-size: %12px; background: transparent;
}
#LayersList {
    background: %4; border: none; border-radius: 0; outline: none; padding: 0;
}
#LayersList::item {
    background: transparent; border: none; border-radius: 0;
    padding: 0; margin: 0;
}
#LayersList::item:hover { background: %7; }
#LayersList::item:selected { background: transparent; color: %3; }
#LayersList::item:selected:hover { background: %7; }
#LayerRow { background: transparent; border-radius: %6; }
#LayerRow:hover { background: %7; }
#LayerName {
    color: %3; background: transparent; padding: 0 4px 0 0;
}
/* The active layer is a selection, so the row takes the accent fill and the
   label the on-accent text -- pairing them is what Fluent does and stops the
   hard black/white on a pale grey that read as a colour bug. Weight, not
   colour, is what distinguishes the label. */
#LayerRow[wpSelected="true"] { background: %29; }
#LayerRow[wpSelected="true"]:hover { background: %30; }
/* Where a drag would land: a line above the row for "before it", a line below
   it for "after it", a filled row for "inside this group". Which side is which
   is not a detail -- the view's own drop indicator can only draw a line, and it
   drew it on the top edge while the drop went underneath the row, so the rail
   said "here" and did the opposite. A collapsed group also has to be droppable
   into, which no line can express. */
#LayerRow[wpDropBefore="true"] { border-top: 3px solid %14; }
#LayerRow[wpDropAfter="true"] { border-bottom: 3px solid %14; }
/* "Into this group" fills the row like the active one and rings it in the
   on-accent colour: the row a drop lands in is often the *active* row, and a
   ring in the accent, on a row already filled with the accent, is a ring you
   cannot see. The name follows the fill, or it is dark on blue. */
#LayerRow[wpDropInto="true"] { background: %14; border: 2px solid %18; }
#LayerRow[wpDropInto="true"] #LayerName { color: %18; font-weight: 600; }
#LayerRow[wpActive="true"] { background: %14; }
#LayerRow[wpActive="true"] #LayerName { color: %18; font-weight: 600; }
#LayerRow[wpActive="true"]:hover { background: %15; }
/* A hidden folder dims everything underneath it without changing the children's
   own visibility state; the row stays interactive, so this is only paint. */
#LayerRow[wpDimmed="true"] #LayerName { color: %35; }
#LayerRow[wpActive="true"][wpDimmed="true"] #LayerName { color: %36; font-weight: 600; }
/* On the accent row the eye must not pick up a pale hover patch. */
#LayerRow[wpActive="true"] #LayerEyeBtn:hover { background: transparent; }
#LayerEyeBtn, #LayerStripBtn {
    background: transparent; border: none; border-radius: %6;
    padding: 0; min-width: 0; min-height: 0;
}
#LayerEyeBtn:hover, #LayerStripBtn:hover { background: %7; }
#LayerEyeBtn:disabled, #LayerStripBtn:disabled { background: transparent; }
#LayerBackgroundSwatch {
    border: 1px solid %5; border-radius: %6; padding: 0;
    min-width: 0; min-height: 0;
}
#LayerBackgroundSwatch:hover { border-color: %14; }
/* The background is a document property, not a layer, so it gets its own
   pinned strip under the list rather than a row that looks like the rest. */
#LayerBackgroundBar { background: %4; border-top: 1px solid %5; }
#LayerNameEdit {
    background: %9; border: 1px solid %14; border-radius: %6; padding: 2px 4px;
    color: %3; font-weight: 600;
}
#LayerFolderGlyph { background: transparent; }
#FluentToastCard { background: transparent; border: none; }
#FluentToastText { color: %3; background: transparent; }

/* ---- Floating brush-size panel ---- */
#SizeSliderPanel {
    background: %9; border: 1px solid %17; border-radius: %28;
}
#SizeSliderCaption {
    color: %11; font-size: %12px;
}
#SizeSliderValue {
    color: %11; font-size: %12px;
    background: transparent; border: 1px solid transparent;
    padding: 1px 2px; min-height: 0;
}
#SizeSliderValue[wpEditing="1"] {
    color: %3; background: %9; border: 1px solid %14;
}
#PreferencesHint { color: %10; font-size: %12px; }

/* ---- Preferences shell ---- */
/* Windows 11 Settings puts the sections in a rail on the left, not in a tab
   bar across the top: a tab strip has to be one line, and four of these do not
   fit at a readable width. So the nav is a plain list styled as one. */
#SettingsNav { background: transparent; border: none; padding: 0; }
#SettingsNav::item { padding: 7px 10px; border-radius: %6; color: %3; }
#SettingsNav::item:hover { background: %7; }
#SettingsNav::item:selected { background: %14; color: %18; }
#SettingsPage, #SettingsPageBody { background: transparent; }
#SettingsScroll { background: transparent; border: none; }
#SettingsScroll > QWidget > QWidget { background: transparent; }
#SettingsPageTitle { font-size: %24px; color: %3; }
#SettingsPageSub { color: %11; font-size: %12px; }
/* A group heading: "File", "Edit", "Colors". It was the tertiary grey at caption
   size, where a one-pixel stroke is more antialiasing than ink -- the heading
   rendered at about half the contrast the token asks for and read as a smear
   above the first row rather than as a heading. Secondary grey and a little
   weight, and the space above it comes from the layout rather than from a
   padding here, so a short window cannot clip the top off a letter. */
#SettingsSection {
    color: %11; font-size: %12px; font-weight: 600;
}
#SettingsRow { background: transparent; border-radius: %6; padding: 8px 10px; }
#SettingsRow:hover { background: %7; }
#SettingsRowTitle { color: %3; }
#SettingsRowDesc { color: %11; font-size: %12px; }
#SettingsKeyValue { color: %11; }
#SettingsFilter { max-width: 280px; }
#ShortcutKey { font-family: "%1"; text-align: center; padding: 5px 8px; }
#ShortcutKey:focus { border-color: %14; }
#ShortcutReset { border: none; background: transparent; color: %11; padding: 4px 8px; }
#ShortcutReset:hover { color: %3; text-decoration: underline; }
#ShortcutWarning { color: %15; font-size: %12px; }
#SettingsSwatch { border-radius: %6; }
#SettingsAboutBlurb { color: %11; }
)QSS")
        // Positional, and every marker must appear in the sheet above:
        // QString::arg() replaces the lowest marker that is *still present*, so
        // one token the sheet does not reference shifts every value after it by
        // one. That is how the multi-selection fill ended up painting with the
        // gallery chevron's height. The assert at the bottom catches the next
        // one the moment it is introduced.
        .arg(t.fontFamily)
        .arg(QString::number(t.pxBase))
        .arg(c(t.textPrimary))
        .arg(c(t.window))
        .arg(c(t.divider))
        .arg(radiusSm)
        .arg(c(t.controlHover))
        .arg(c(t.controlPressed))
        .arg(c(t.surfaceHigh))
        .arg(c(t.textTertiary))
        .arg(c(t.textSecondary))
        .arg(QString::number(t.pxCaption))
        .arg(QString::number(t.toolbarBtn - 6))   // min size
        .arg(c(t.accent))
        .arg(c(t.accentHover))
        .arg(c(t.surfaceAlt))
        .arg(c(t.controlStroke))
        .arg(c(t.textOnAccent))
        .arg(c(t.controlStrokeSecondary))
        .arg(c(t.accent))                          // focus/hover border reuse
        .arg(c(t.workspace))
        .arg(c(t.controlStrokeSecondary))          // scrollbar handle
        .arg(c(t.controlHover))                    // scrollbar hover
        .arg(QString::number(t.pxTitle + 4))
        .arg(QString::number(t.pxBase + 1))
        .arg(QString::number(2 * t.toolbarBtn - 6))// big tool button min size
        .arg(QString::number(4))                   // popup menu bottom padding
        .arg(QString::number(t.radiusXl))          // floating panel radius
        .arg(c(t.selectionFill))                   // multi-selection row fill
        .arg(c(t.selectionHover))                  // multi-selection row hover
        .arg(c(t.danger))                          // the destructive button
        .arg(QString::number(t.menuItemPadX))      // menu row, right
        .arg(QString::number(t.menuItemPadPlain))  // menu row, left, no icons
        .arg(QString::number(t.menuItemPadIcon))    // menu row, left, with icons
        .arg(c(t.textDisabled))                    // dimmed layer row label
        .arg(c(t.textOnAccentDisabled))            // dimmed active layer label
        ;
    // A surviving marker means the chain above is out of step with the sheet.
    Q_ASSERT(!qss.contains(QLatin1Char('%')));
    return qss;
}

// ------------------------------------------------------------- icons -----

static const char* kTokenMarker = "#3b3b3b";

QIcon icon(const QString& name, int px, const QColor& tint) {
    const QColor colour = tint.isValid() ? tint : tokens().icon;
    const QString key = name + QLatin1Char('|') + QString::number(px) +
                        QLatin1Char('|') + colour.name();
    if (g_iconCache.contains(key))
        return g_iconCache.value(key);

    QFile f(QStringLiteral(":/assets/icons/%1.svg").arg(name));
    QIcon ic;
    if (f.open(QIODevice::ReadOnly)) {
        QString data = QString::fromUtf8(f.readAll());
        data.replace(QLatin1String(kTokenMarker), colour.name());
        QSvgRenderer renderer(data.toUtf8());
        // Render at 2x for high-DPI crispness.
        QPixmap pm(QSize(px * 2, px * 2));
        pm.fill(Qt::transparent);
        pm.setDevicePixelRatio(2.0);
        QPainter p(&pm);
        renderer.render(&p, QRectF(0, 0, px, px));
        p.end();
        ic = QIcon(pm);
        ic.setIsMask(true);
    }
    g_iconCache.insert(key, ic);
    return ic;
}

QIcon tintedIcon(const QString& name, int px, const QColor& color) {
    QFile f(QStringLiteral(":/assets/icons/%1.svg").arg(name));
    QIcon ic;
    if (f.open(QIODevice::ReadOnly)) {
        QString data = QString::fromUtf8(f.readAll());
        data.replace(QLatin1String(kTokenMarker), color.name());
        QSvgRenderer renderer(data.toUtf8());
        QPixmap pm(QSize(px * 2, px * 2));
        pm.fill(Qt::transparent);
        pm.setDevicePixelRatio(2.0);
        QPainter p(&pm);
        renderer.render(&p, QRectF(0, 0, px, px));
        p.end();
        ic = QIcon(pm);
    }
    return ic;
}

void clearIconCache() { g_iconCache.clear(); }

void reapplyIcons(QWidget* root) {
    if (!root) return;
    const auto widgets = root->findChildren<QWidget*>();
    for (QWidget* w : widgets) {
        const QString iconName = w->property("wpIconName").toString();
        if (iconName.isEmpty()) continue;
        const int px = w->property("wpIconPx").toInt();
        const int size = px > 0 ? px : 20;
        if (auto* b = qobject_cast<QAbstractButton*>(w)) {
            if (b->isChecked() && b->isCheckable())
                b->setIcon(tintedIcon(iconName, size, tokens().iconOnAccent));
            else
                b->setIcon(icon(iconName, size));
        }
    }
    // Menu items are QActions, so they never show up in the widget walk above.
    const auto actions = root->findChildren<QAction*>();
    for (QAction* a : actions) {
        const QString iconName = a->property("wpIconName").toString();
        if (iconName.isEmpty()) continue;
        const int px = a->property("wpIconPx").toInt();
        const int size = px > 0 ? px : 18;
        if (a->isChecked())
            a->setIcon(tintedIcon(iconName, size, tokens().iconOnAccent));
        else
            a->setIcon(icon(iconName, size));
    }
}

void refreshIcon(QAbstractButton* b) {
    if (!b) return;
    const QString name = b->property("wpIconName").toString();
    if (name.isEmpty()) return;
    const int px = b->property("wpIconPx").toInt();
    const int size = px > 0 ? px : 20;
    if (b->isChecked() && b->isCheckable())
        b->setIcon(tintedIcon(name, size, tokens().iconOnAccent));
    else
        b->setIcon(icon(name, size));
}

void setActionIcon(QAction* action, const QString& iconName, int px) {
    action->setProperty("wpIconName", iconName);
    action->setProperty("wpIconPx", px);
    if (action->isChecked())
        action->setIcon(tintedIcon(iconName, px, tokens().iconOnAccent));
    else
        action->setIcon(icon(iconName, px));
}

void setIcon(QWidget* w, const QString& iconName, int px) {
    w->setProperty("wpIconName", iconName);
    w->setProperty("wpIconPx", px);
    if (auto* b = qobject_cast<QAbstractButton*>(w))
        b->setIcon(icon(iconName, px));
}

void noteMenuIcons(QMenu* menu) {
    if (!menu)
        return;
    // Re-read on every open rather than once at build time: a menu gains and
    // loses actions at runtime (the context menu enables and disables them, the
    // theme menu fills itself in), and an answer computed at construction is
    // only right until the first change.
    auto mark = [menu] {
        bool any = false;
        for (QAction* a : menu->actions()) {
            if (a->isSeparator())
                continue;
            if (!a->icon().isNull()) {
                any = true;
                break;
            }
        }
        menu->setProperty("wpIcons", any ? 1 : 0);
    };
    mark();
    // once: the connection belongs to the menu, and the property is what the
    // stylesheet reads, so a later theme change needs nothing here.
    QObject::connect(menu, &QMenu::aboutToShow, menu, mark);
}

} // namespace Theme