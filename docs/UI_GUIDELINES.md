# HyperRoute: Cross-Platform UI Design Specification

This document is the standing UI design specification for HyperRoute across all graphical surfaces:
1. The native C++ desktop workspace (`hyperroute-gui`).
2. The KiCad 10.0.9 IPC and action plugin windows (`kicad_plugin/`).
3. The embedded local browser viewers and offline HTML reports (`src/live_view.cpp`, `src/live_view_3d.cpp`, `src/live_scene.cpp`, `src/gerber_view.cpp`, `src/audit_report.cpp`, `tools/visual_report.py`).

For primary-source verification and the audit of existing code, see [docs/research/apple-hig-2026-12-27/NOTES.md](research/apple-hig-2026-12-27/NOTES.md).

## 1. Core Mandate

1. **Follow Apple Human Interface Guidelines (HIG) on all platforms.** Every HyperRoute UI on macOS, Windows, and Linux must follow Apple HIG rules for visual hierarchy, clarity, deference to engineering content, spacing, typography, color contrast, non-destructive workflows, truthful feedback, and accessibility.
2. **Use native platform look, feel, and conventions on every OS.** Controls, window chrome, menu bar placement, dialog button order, modifier keys, standard file/color/print dialogs, system themes, and accessibility APIs must match the host operating system. Never force macOS button order onto Windows or Windows button order onto macOS or GNOME.
3. **Never compromise design correctness.** A display filter, theme, zoom animation, or UI preview must never weaken a design rule, hide an active DRC/ERC fault as a pass, or alter deterministic router output bytes.

## 2. Design Principles

Apply Apple's HIG design principles to PCB and schematic engineering workflows:

- **Simplicity and hierarchy:** Put the PCB or schematic canvas at the center of attention. Separate navigation, active tools, selected-object properties, and status clearly by position, type weight, and spacing.
- **Familiarity:** Use standard OS widgets and standard OS shortcuts so engineers can apply existing habits without relearning basic controls.
- **Agency and non-destructive control:** Never trap the user in a modal flow without a clear escape path. Preview copper, schematic, and rule edits before writing files, and make every accepted edit reversible through Undo.
- **Flexibility:** Support arbitrary window sizes, multi-monitor mixed DPI, light/dark/high-contrast themes, and keyboard-only operation.
- **Deference and craft:** Keep chrome quiet so copper layers, pads, ratsnest lines, and DRC markers stay legible. Use translucent materials only on system-provided chrome, never over circuit geometry.

## 3. Windowing, Split Views, Sidebars, Inspectors, and Toolbars

1. **Workspace structure:** Use a resizable split-view layout:
   - Leading pane: project, sheet, or category navigation sidebar. Limit sidebar navigation to at most two hierarchy levels; use a content list pane if deeper hierarchy is required.
   - Center pane: primary 2D/3D PCB or schematic canvas (or main content view).
   - Trailing pane: contextual inspector for the active selection and layer controls.
   - Optional bottom pane: collapsible utility drawer (BOM, Checks, Terminal, Fab) when the task needs it.
2. **Bottom-edge safety rule:** Never place primary commands (such as Run, Save, or Appearance toggles) or the sole display of a critical error at the bottom edge of a window or at the bottom of a sidebar. Users frequently move windows so the bottom edge sits below the display edge.
3. **Split-view dividers and recovery:**
   - Use thin `1 pt` dividers by default (use a thicker divider only when strong adjacent borders obscure it).
   - Enforce minimum and maximum pane sizes so dividers never vanish off-screen.
   - Allow users to hide secondary panes (sidebar, inspector, bottom drawer) and provide at least two ways to reveal each hidden pane: a toolbar toggle and a View menu command with a keyboard shortcut.
   - Persist window geometry and pane widths per user outside the repository, clamping restored bounds to visible monitors on launch.
4. **Toolbars:**
   - Organize toolbar items into three logical zones: **Leading** (sidebar toggle, navigation, document title/menu — not customizable), **Center** (frequent contextual actions — customizable and eligible for overflow), and **Trailing** (inspector toggle, search field, primary action, More/overflow menu — always visible).
   - Limit toolbar controls to at most three visual groups.
   - Never hide a command only in the toolbar: **every toolbar command must also exist in the menu bar**.
   - Avoid putting a Settings button in the main window toolbar; place Settings in the standard OS menu (`App > Settings...` on macOS, `File` or `Edit > Settings...` on Windows/Linux) with its standard shortcut.
5. **Document window chrome:**
   - Use native window chrome and title bars on each OS.
   - Reflect dirty/unsaved document state natively (`NSWindow.isDocumentEdited` on macOS; standard modified indicator in title on Windows/Linux) and associate the file path (`NSWindow.representedURL` on macOS) when a saved board is open.
   - Never force `ALWAYS_ON_TOP` / `wx.STAY_ON_TOP` on standard dialogs or preview windows.

## 4. Layout, Spacing, Alignment, and Typography

1. **Spacing and grouping:**
   - Group related controls with whitespace first; add inset groups, cards, or separators only when they improve scanning. Never draw an unnecessary box border around every individual field.
   - Use a consistent `4 pt` base grid (`4 / 8 / 12 / 16 / 24 pt` spacing steps).
   - Keep at least `12 pt` padding around bezeled controls in dense tool clusters and `16–20 pt` margins inside panes and dialogs.
2. **Alignment:**
   - Left-align text labels and body copy in left-to-right locales.
   - Right-align comparable numeric table columns (lengths, clearances, currents, via counts, costs).
3. **System fonts and scale:**
   - Use the native system UI font on each platform: **SF Pro** on macOS, **Segoe UI Variable** on Windows, and the active desktop UI font on Linux (Qt 6 system font).
   - Follow platform legibility floors:
     - **macOS:** `13 pt` default body, `10 pt` absolute minimum (captions/footnotes only). Follow macOS built-in text style hierarchy (`Large Title 26/32`, `Title 1 22/26`, `Title 2 17/22`, `Title 3 15/20`, `Headline Bold 13/16`, `Body 13/16`, `Callout 12/15`, `Subheadline 11/14`, `Footnote 10/13`, `Caption 10/13`).
     - **Windows:** `14 epx` default body (`20 epx` line height), `12 epx` absolute minimum (`14 epx` minimum for Semibold emphasis).
     - **Linux and browser views:** `13–14 px` default body, `12 px` minimum for interactive controls and labels (never use `10 px` or `10.5 px` text for controls or badges).
4. **Technical numerals and units:**
   - Use tabular / monospaced digits (`font-variant-numeric: tabular-nums` or monospaced font) for all coordinates, dimensions, clearances, impedances, currents, pass counts, and timestamps so live readouts do not jitter.
   - Always show units (`mm`, `um`, `mil`, `ohm`, `A`, `ps`, `C`) beside engineering numbers.
   - Never truncate filenames, net names, layer names, units, or error codes without a tooltip or expandable view that reveals the complete value.
5. **HiDPI and text scaling:**
   - Support per-monitor DPI scaling without artificial upper clamps (never clamp to `1.5x`; support at least `100%` to `250%` and live monitor-change updates).
   - Note that macOS does not provide system-wide Dynamic Type; HyperRoute must provide an in-app UI text-scale setting that scales up to at least `200%` cleanly without clipped labels or overlapping controls, while honoring OS text scaling on Windows and Linux.

## 5. Semantic Color, Materials, Appearance Modes, and Contrast

1. **Semantic color roles:**
   - Bind all UI surfaces, text, borders, and accents to semantic roles (`canvas`, `windowBackground`, `sidebarBackground`, `controlBackground`, `textPrimary`, `textSecondary`, `textMuted`, `separator`, `accent`, `focusRing`, and semantic status roles `ok`, `warn`, `error`, `info`, `destructive`).
   - Never hard-code fixed dark or light RGB colors in UI chrome or dialogs.
   - Keep board/canvas copper palettes separate from UI chrome themes (item 444) so switching UI appearance never changes net or layer meaning.
2. **Appearance modes:**
   - Follow the OS appearance setting by default (`System`), with explicit `Light` and `Dark` overrides in preferences.
   - Detect OS appearance natively on all three platforms and update live at runtime without restarting:
     - **macOS:** `NSAppearance` (`effectiveAppearance`) and `NSWorkspace` accessibility notifications.
     - **Windows:** Registry `AppsUseLightTheme` / `UISettings`, `SPI_GETHIGHCONTRAST`, and `WM_SETTINGCHANGE` / `WM_THEMECHANGED`.
     - **Linux:** XDG Desktop Portal `org.freedesktop.portal.Settings` (`org.freedesktop.appearance` `color-scheme`, `accent-color`, `contrast`, `reduced-motion`), with desktop toolkit fallback.
   - Support **High Contrast / Increased Contrast** modes on all platforms, using OS system contrast brushes on Windows (`SystemColor*`) and verified high-contrast palettes on macOS and Linux.
3. **Contrast targets (adopted WCAG 2.2 AA baseline + Apple Dark Mode target):**
   - Normal text (`< 18 pt` regular or `< 14 pt` bold): **>= 4.5:1** contrast ratio against its rendered background in Light, Dark, and High Contrast modes.
   - Large text and required non-text UI components (control borders, icons, focus rings, status indicators): **>= 3.0:1**.
   - Custom small text and dense technical readouts: target **>= 7.0:1** (WCAG AAA / Apple Dark Mode recommendation).
   - Measure actual composited foreground/background pairs; do not assume a translucent background passes contrast.
4. **Never rely on color alone:**
   - Pair every status color (pass, warning, error, obsolete, shortage, added/moved/removed copper) with at least one non-color cue: text label, distinct icon/glyph, line style (solid/dashed/crosshatch), or shape.
   - Honor macOS `Differentiate Without Color` and verify all states in grayscale.
5. **Materials and Reduce Transparency:**
   - Use translucent materials (macOS Liquid Glass / vibrancy, Windows Mica/Acrylic) only in native navigation or toolbar chrome where the OS supplies them.
   - Never place blur or translucency over PCB copper, schematic wires, or inspection tables.
   - Provide solid, opaque fallbacks whenever OS `Reduce Transparency` or `High Contrast` is active.

## 6. Menus, Keyboard Shortcuts, and Command Discovery

1. **Menu bar structure:**
   - Provide a complete native menu bar using standard top-level order when applicable:
     - **macOS (global screen-top menu bar):** `HyperRoute`, `File`, `Edit`, `View`, `<Domain menus: Route, Place, Inspect>`, `Window`, `Help`.
     - **Windows and Linux (per-window menu bar or native desktop header menu):** `File`, `Edit`, `View`, `<Domain menus>`, `Window`, `Help` (with `Settings...` in `File` or `Edit`, and `About HyperRoute` in `Help`).
   - Do not create empty placeholder menus (omit `Format` when unused).
   - Update toggle menu items dynamically to match current state (`Show Sidebar` / `Hide Sidebar`, `Show Inspector` / `Hide Inspector`).
   - End commands that require further user input in a dialog with an ellipsis (`Open...`, `Save As...`, `Import CLI...`, `Export Gerber...`).
2. **Platform-native shortcut mapping:**
   - Use `Primary` = `Cmd` (`⌘`) on macOS and `Ctrl` on Windows and Linux. Never hard-code `Ctrl` on macOS.
   - Display platform-native shortcut glyphs on macOS (`⌘`, `⇧`, `⌥`, `⌃`) and standard text labels on Windows and Linux (`Ctrl+`, `Shift+`, `Alt+`).
   - Never override OS-reserved shortcuts (`Cmd+Space`, `Cmd+Tab`, `Cmd+H`, `Alt+Tab`, `Win+*`, `Alt+F4`).
3. **Command discovery:**
   - Expose all commands in menus (enabling macOS Help-menu search) and in the keyboard command palette (`Cmd+K` on macOS, `Ctrl+K` on Windows/Linux).
   - Use context menus for frequent selection-specific actions, never as the only path to a feature.

## 7. Dialogs, Alerts, Sheets, Standard Pickers, and Non-Destructive Workflows

1. **Choose the least interruptive container:**
   - **Inline UI / Inspector:** default choice for parameter editing, validation errors, and continuous adjustment.
   - **Popover:** brief contextual controls anchored to a button or canvas object.
   - **Window-modal sheet / parent-modal dialog:** focused task tied to one document (Save As, Import CLI, Sync Preview). On macOS, a sheet must allow the user to interact with other open app windows.
   - **Alert:** only for critical decisions or irreversible data loss that cannot be undone. Never show an alert for routine undoable edits.
2. **Alert wording and button rules:**
   - Title: short, specific description of the situation or question.
   - Body: concise consequence and recovery detail (never repeat the title).
   - Action buttons: use specific one- or two-word imperative verbs (`Save`, `Discard Changes`, `Reset Options`, `Route Board`, `Apply`). Never use generic `Yes` or `No`. Use `OK` only for purely informational notices with one button. Always label the cancel button `Cancel`.
   - Default and Cancel keys:
     - `Esc` (and `Cmd+.` on macOS) activates `Cancel`.
     - `Return` / `Enter` activates the primary non-destructive button.
     - **Never assign the primary/default role (`Return`) to a destructive button** (such as `Delete`, `Discard Changes`, or `Reset All`) and **never make `Cancel` the default button**. For dangerous confirmations, leave no button as default so accidental `Return` cannot destroy work.
     - On macOS, apply Apple's destructive style when the destructive outcome was not the user's explicit primary intent (for example `Don't Save` in a close prompt).
3. **Unsaved changes and destructive safety:**
   - Prompt before closing a window, reloading a board, or switching documents when `GuiDocument::dirty()` is true (`Save`, `Don't Save` / `Discard Changes`, `Cancel`).
   - Require confirmation (or full Undo support) before bulk destructive resets such as `Reset All Options`.
4. **Pervasive named Undo and Redo:**
   - Put Undo and Redo at the top of the `Edit` menu with named action titles (`Undo Move Footprint U1`, `Redo Set Board Property`).
   - Highlight or scroll to the restored object when Undo/Redo changes off-screen content.
   - Group related batch edits (such as inspector multi-edit, route apply, or schematic sync) into one atomic Undo step.
   - Keep unlimited undo depth for the open session (bounded only by explicit safety limits documented to the user).
5. **Standard OS pickers:**
   - Always use native OS pickers for file open, file save, folder selection, color selection, and printing. Never shell out to `osascript`, `zenity`, or `kdialog` when native OS APIs or XDG Desktop Portals exist.

## 8. Progress, Feedback, and Error States

1. **Progress indicators:**
   - Use a **determinate** progress bar whenever total work is known (file export, DRC stage count, sample count `N/64 spp`, fixed-round placement).
   - Use an **indeterminate** progress indicator when total duration is unknown. Switch from an indeterminate bar to a determinate bar once total work becomes known; never swap between a circular spinner and a linear bar.
   - Report truthful progress and descriptive stage names (`Refilling zones`, `Checking KiCad 10.0.9 DRC`, `Routing pass 4: 12 conflicts`) rather than vague labels like `Loading...`.
   - Provide a reachable `Cancel` action for every long operation (`> 1 s`). Confirm cancellation only when stopping loses unrecoverable work, and state clearly what partial state remains (for example `Stop and Keep Best Route`).
2. **Inline validation and errors:**
   - Validate form inputs inline beside the field, keep the user's typed text intact, and state the exact rule and units (`Track width must be at least 0.15 mm`).
   - Every error message must identify: (a) what failed, (b) the affected file, net, or object, and (c) the next action the user can take.
3. **No time-boxed auto-dismissing errors:**
   - Never rely on an auto-dismissing floating toast (`2–4 s` timeout) for validation errors, failed saves, or required warnings. Use a persistent inline banner or dismissible status area that remains readable until the user fixes the issue or dismisses it explicitly.

## 9. Accessibility

1. **Native accessibility tree (shell and canvas):**
   - Every interactive control and meaningful canvas object (footprints, pads, nets, tracks, DRC/ERC markers) must expose accessible **name**, **role**, **value/state**, **bounds**, **available actions**, **focus**, and **change notifications** through the host OS API (`NSAccessibility` on macOS, UI Automation on Windows, AT-SPI2 on Linux).
2. **Full keyboard operability:**
   - Every core workflow (open, search, navigate panes, toggle layers, edit properties, run route/audit, inspect errors, apply/discard preview, save, quit) must work with keyboard only.
   - Maintain a logical `Tab` / `Shift+Tab` order, clear high-contrast focus rings (`>= 3:1`), arrow-key navigation inside lists, trees, and toolbars, and `F6` / `Shift+F6` (Windows/Linux) or `Ctrl+F6` (macOS) pane cycling.
   - Never trap keyboard focus inside a 2D/3D canvas; provide keyboard pan/zoom/selection and an explicit key (`Esc` / `Tab`) to leave canvas focus.
3. **Hit targets:**
   - **macOS:** default `28x28 pt`, minimum `20x20 pt`.
   - **Windows and Linux:** minimum `24x24 epx/px` for compact toolbar buttons, `32x32 epx/px` preferred for primary controls.
4. **System accessibility preferences:**
   - Honor **Reduce Motion** (replace animated camera flies, 2D/3D transitions, and slide animations with instant or brief fade updates), **Increase / High Contrast**, **Reduce Transparency**, **Differentiate Without Color**, and **200% text scaling**.

## 10. Platform-Native Control Rules Matrix

**Decision 51 (27 December 2026).** Lee selected Qt 6 for the Linux shell in item 518.
Use Qt Widgets on GNOME and KDE Plasma. Follow the active desktop style for window controls, menus, keyboard shortcuts and dialog buttons.
The KiCad plugin continues to use wxPython.

| Requirement | macOS (AppKit / SwiftUI) | Windows (WinUI 3 / Fluent / Win32) | Linux (Qt 6 on GNOME and KDE Plasma) |
| --- | --- | --- | --- |
| **Native widget toolkit** | AppKit (`NSView` / `NSControl`) or SwiftUI shell controls | WinUI 3 / Fluent controls (or themed Win32 Common Controls) | Qt Widgets (`QWidget`) with active desktop QStyle |
| **Window chrome** | System traffic-light buttons (top-left), unified title/toolbar, `NSWindow.representedURL`, `isDocumentEdited` | Native caption buttons (top-right), DWM dark/light titlebar (`DWMWA_USE_IMMERSIVE_DARK_MODE`), per-monitor DPI v2 | Use the decorations of the active compositor |
| **Menu bar placement** | Global screen-top `NSMenu` (`HyperRoute`, `File`, `Edit`, `View`, domain menus, `Window`, `Help` with search) | Per-window menu bar at top of window (or Fluent `MenuBar`), `Alt` access keys | Per-window menu bar above toolbar (or desktop global menu via DBusMenu when configured) |
| **Dialog button order (LTR)** | `[Destructive/Other]   [Cancel] [Primary]` (Cancel leading-left; default Primary trailing-right) | `[Primary] [Secondary] [Cancel/Close]` (Primary leftmost; safe Cancel/Close rightmost) | `QDialogButtonBox` using active platform style (`KdeLayout` / `GnomeLayout`) — never hard-code one Linux order |
| **Primary modifier** | `Cmd` (`⌘`) | `Ctrl` | `Ctrl` |
| **Standard shortcuts** | `⌘O` Open, `⌘S` Save, `⇧⌘S` Save As, `⌘Z` Undo, `⇧⌘Z` Redo, `⌘F` Find, `⌘K` Command Palette, `⌘,` Settings, `⌥⌘I` Inspector, `⌘W` Close, `⌘Q` Quit, `Esc`/`⌘.` Cancel | `Ctrl+O` Open, `Ctrl+S` Save, `Ctrl+Shift+S` Save As, `Ctrl+Z` Undo, `Ctrl+Y` (and `Ctrl+Shift+Z`) Redo, `Ctrl+F` Find, `Ctrl+K` Command Palette, `Ctrl+,` Settings, `F6`/`Shift+F6` Panes, `Ctrl+W` Close, `Alt+F4` Quit, `Esc` Cancel | Use `QKeySequence::StandardKey` and respect desktop shortcuts. Preserve user bindings for Preferences and the side pane. |
| **Standard OS dialogs** | `NSOpenPanel`, `NSSavePanel`, `NSColorPanel`, `NSPrintPanel` | `IFileOpenDialog` / `IFileSaveDialog` (or Windows App SDK pickers), WinUI `ColorPicker` / `ChooseColorW`, native Print dialog | `QFileDialog`, `QColorDialog`, `QPrintDialog` with XDG Portal integration in sandboxes |
| **System theme and accessibility tokens** | `NSAppearance` (Light/Dark), `NSColor` semantic colors (`controlAccentColor`), `NSWorkspace` Increase Contrast, Reduce Motion, Reduce Transparency, Differentiate Without Color | Registry `AppsUseLightTheme` / `UISettings`, `SystemColor*` High Contrast themes (`SPI_GETHIGHCONTRAST`), accent color, Windows text scaling, Reduce Motion (`SPI_GETCLIENTAREAANIMATION`) | XDG Settings Portal `org.freedesktop.appearance` + active `QPalette` |
| **Accessibility API** | `NSAccessibility` / `NSAccessibilityElement` (tested with VoiceOver) | Windows UI Automation providers (`IRawElementProvider*`; tested with Narrator and NVDA) | Connect `QAccessibleInterface` to AT-SPI2. Test with Orca. |
| **KiCad 10.0.9 plugin (`wxPython`)** | `CreateStdDialogButtonSizer`, native Cocoa controls via `wx`, no `STAY_ON_TOP`, no `YES_NO` | `CreateStdDialogButtonSizer`, native Win32 controls via `wx`, no `STAY_ON_TOP`, no `YES_NO` | `CreateStdDialogButtonSizer`, native desktop controls via `wx`, no `STAY_ON_TOP`, no `YES_NO` |

## 11. Hybrid Desktop Architecture Contract

High-density PCB and 3D CAD rendering requires GPU acceleration (Direct3D 11, Metal, OpenGL/Vulkan), while Apple HIG and native OS accessibility require native platform controls. HyperRoute adopts a **hybrid architecture**:

1. **Shared headless C++20 core (`kr_core`):** Owns `GuiDocument` (single local design + named Undo/Redo history + revision checks), `GuiOptionState`, `GuiThemeTokens`, validation rules, search index, and background command runners. Contains zero windowing or toolkit calls.
2. **Native platform shell (per OS):** Owns the main window chrome, menu bar, toolbar, split views, sidebar, inspector forms, preferences window, alerts/sheets, standard pickers, and platform shortcut table.
3. **Embedded GPU viewport panes:** The 2D PCB, 2D schematic, and 3D WebGL/OpenGL/DX11/Metal canvases mount inside native split-view containers and render off the UI thread where needed (item 417).
4. **Canvas accessibility provider:** Each embedded GPU canvas exposes a synchronized accessibility tree of interactive document objects (footprints, pins, nets, DRC/ERC markers) with screen coordinates, semantic names, roles, and keyboard commands to `NSAccessibility`, UI Automation, or AT-SPI2.

## 12. Embedded Browser Viewers and Offline HTML Reports

All HTML/CSS/JS interfaces generated by HyperRoute (`src/live_view.cpp`, `src/live_view_3d.cpp`, `src/live_scene.cpp`, `src/gerber_view.cpp`, `src/audit_report.cpp`, `src/dc_cases.cpp`, `src/emc_audit.cpp`, `src/spice_sim.cpp`, `tools/visual_report.py`, `tools/review_record.py`, `tools/route_pictures.py`, `tools/publish_dashboard.py`) must follow these rules:

1. **Adaptive color schemes:** Support both Light and Dark modes via `@media (prefers-color-scheme: light)` and `@media (prefers-color-scheme: dark)` plus an optional manual toggle (preserving `src/audit_report.cpp`'s existing dark-mode media query and extending all other viewers and reports). Support `@media (prefers-contrast: more)` and `@media (forced-colors: active)`.
2. **Reduced motion:** Gate every camera transition, 2D/3D morph, and fly-through animation behind `@media (prefers-reduced-motion: reduce)` and provide instant state changes when reduced motion is active.
3. **Typography and contrast:** Use system UI font stacks, `>= 12 px` minimum interactive text size (raising `10 px` / `10.5 px` badges and group labels in `live_view.cpp` and `live_scene.cpp`), `font-variant-numeric: tabular-nums` on all numeric metrics, and WCAG 2.2 AA (`>= 4.5:1` text, `>= 3:1` controls/focus rings).
4. **Preserve and complete canvas keyboard shortcuts (never intercept text inputs):**
   - Preserve all existing working viewer shortcuts:
     - `src/live_scene.cpp`: `Arrow*` (orbit), `Shift+Arrow*` (pan), `+`/`=`/`-` (zoom), and `H` (toggle controls — must ignore keystrokes while an `<input>`, `<select>`, or `<textarea>` has focus).
     - `src/gerber_view.cpp`: `F` (fit board to viewport).
     - `tools/visual_report.py`: `Escape` (clear selected revision change).
   - Extend every interactive canvas viewer (`live_view.cpp` 2D `#board`, `live_view_3d.cpp` `#board3d`, `live_scene.cpp`, `gerber_view.cpp`, and `visual_report.py` `#diff-canvas`) so all of them support `tabindex="0"` focus, `Arrow*` (pan in 2D / orbit in 3D), `Shift+Arrow*` (pan in 3D), `+`/`=`/`-` (zoom), `F` or `0` (fit/reset view), and `Escape` (clear selection), plus onscreen button equivalents.
5. **Keyboard focus and ARIA live regions:**
   - Use native `<button>`, `<input>`, `<select>`, and `<a>` elements — replace clickable non-focusable `<tr>` rows (such as `live_view.cpp` BOM rows) with keyboard-focusable controls, preserving focusable `<button class="si-row-btn">` rows in `live_scene.cpp`.
   - Provide visible `:focus-visible` focus rings (`>= 3:1`) on every interactive control across all viewers and reports.
   - Use landmarks (`<header>`, `<nav>`, `<main>`, `<aside>`) and `aria-pressed` / `aria-selected` on toggles and tabs.
   - Preserve existing `aria-live="polite"` regions (`#scene-ref` and `#scene-proj-badge` in `src/live_scene.cpp:1559-1560`) and `role="alert"` (`#scene-error` in `src/live_scene.cpp:1658`), and add missing `aria-live="polite"` / `role="status"` announcements for routing stage and selection updates (`#stage`, `#net-info`, `#bom-sel-info` in `live_view.cpp`), scene export/progress/warning status (`<output>`, `#scene-warning` in `live_scene.cpp`), Gerber status and partial-input banner (`#status`, `#banner` in `gerber_view.cpp`), and revision-diff/report selection updates (`visual_report.py`).

## 13. Auditable Compliance Checklist

Every UI pull request must verify the items below that apply to its touched surface:

1. **Native controls and chrome:** Native widgets, title bar, menu bar, and pickers are used on macOS, Windows, and Linux; no `osascript`/`zenity`/`kdialog` fallback on supported desktop paths; no `wx.STAY_ON_TOP` on standard dialogs.
2. **Layout and resizing:** At minimum window width (`1024x680`) and wide screens (`3840x2160`), no clipped controls, no overlapping labels, dividers stay visible, hidden panes can be restored via View menu and toolbar, and no critical control or sole error sits only at a bottom edge.
3. **Typography and 200% scaling:** Text respects OS minimums (`13 pt` default / `10 pt` min macOS; `14 epx` / `12 epx` min Windows; `>= 12 px` interactive browser/Linux), tabular numerals align live readouts, units are never clipped, and `200%` scale renders cleanly across monitors.
4. **Appearance and contrast:** Light, Dark, and High Contrast modes pass WCAG 2.2 AA (`>= 4.5:1` normal text, `>= 3:1` large text and non-text UI; target `>= 7:1` small custom text), including custom canvas overlays.
5. **Color-independent state:** Grayscale inspection confirms every error, warning, selection, diff category, and part status has a non-color cue (text, icon, or pattern).
6. **Menus and shortcuts:** Every toolbar command appears in the menu bar; `Cmd` is used on macOS and `Ctrl` on Windows/Linux; zero conflicts with OS-reserved shortcuts.
7. **Dialogs and recovery:** Button order matches the host OS (`Cancel` left / `Primary` right on macOS and GNOME; `Primary` left / `Cancel` right on Windows; `QDialogButtonBox` on Linux); specific action verbs replace `Yes`/`No`; destructive buttons are never default (`Return`); closing dirty documents prompts safely; Undo/Redo displays named actions and reveals restored targets.
8. **Progress and errors:** Determinate bars track known work; long jobs have working `Cancel`; inline field validation preserves typed text; errors explain cause and next step and never auto-dismiss on a timer.
9. **Accessibility and keyboard-only flow:** Complete launch-to-save workflow succeeds with keyboard only; focus rings stay visible; no canvas focus trap; shell and sample canvas objects are navigable and actionable in VoiceOver (macOS), NVDA/Narrator (Windows), and Orca (Linux).
10. **Reduced motion and transparency:** Enabling OS Reduce Motion and Reduce Transparency disables non-essential animations and switches translucent chrome to opaque high-legibility surfaces.
