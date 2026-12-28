<!-- Parallel CLI deep research output kept as received. -->
<!-- Run ID: trun_a9856c0370424028afd3ad93eb1cfb99 -->
<!-- Processor: ultra -->
<!-- Date: 2026-12-27 -->
<!-- Prompt: docs/research/apple-hig-2026-12-27/PROMPT.txt -->
<!-- URL: https://platform.parallel.ai/play/deep-research/trun_a9856c0370424028afd3ad93eb1cfb99 -->
# Native Desktop Guidelines for Engineering Workspaces

## Executive Summary

- **Use native structure, not a fixed template:** Apple illustrates a sidebar, canvas, and inspector in a split view; it does not mandate that arrangement or a bottom console. Make panes resizable and recoverable. Apple split views [1]
- **Follow current guidance:** Apple reintroduced its design-principles page in June 2026, updated layout guidance in September, and added Mac touch guidance in October. Liquid Glass is a functional layer for controls and navigation—not a material to spread across an engineering drawing. Apple’s update log · Materials [2] [11]
- **Keep commands accessible beyond the toolbar:** On macOS, Apple says every toolbar item should also be a menu-bar command. Offer keyboard access and preserve standard shortcuts. Apple toolbars [7]
- **Use adaptive colors and readable type:** Apple recommends **13 pt default and 10 pt minimum** for macOS text, semantic colors, and testing light, dark, and increased-contrast appearances. macOS does **not** support Dynamic Type according to the HIG. Typography · Color [4] [4] [8]
- **Adopt a measurable contrast baseline:** WCAG 2.2 AA specifies **4.5:1** for normal text, **3:1** for qualifying large text and required non-text visual information, subject to its exceptions. Treat it as an adopted desktop acceptance standard, not a claim that every WCAG web criterion directly governs every native app. WCAG 2.2 [14] [15]
- **Favor recovery over interruption:** Provide named Undo/Redo, autosave where appropriate, inline validation, and accurate progress. Use alerts sparingly, especially for actions that can be undone. Apple alerts · Undo and redo [3]
- **Platform conventions differ:** macOS uses Command and a screen-level menu bar; Windows commonly uses Ctrl and per-window menus; GNOME and KDE have distinct menu, dialog, and shortcut conventions. Do not impose one platform’s button order on all of them. Apple menu bar · Windows menu bar · Qt dialog buttons [10] [6] [22]
- **A fast viewport still needs an accessible model:** Native controls can supply the surrounding shell, but a custom CAD/EDA canvas needs exposed objects, names, roles, values, actions, focus, and change notifications of its own. Apple custom controls · Microsoft UI Automation providers · GTK accessibility [21] [20] [19]

**How to read this report.** “Apple guidance” describes an identifiable recommendation or documented behavior, not necessarily an App Store requirement or legal obligation. **Engineering recommendation** identifies an interpretation or proposed acceptance target. Check availability and behavior against the OS and toolkit versions your product supports. Linux is not a single desktop environment. This review reflects the cited guidance available through December 2026.

## Apple design principles and workspace architecture

### 1. Principles and the current HIG

Apple’s current HIG is organized around platform guidance, foundations, patterns, and components. Its reintroduced design principles use the headings **Purpose, Agency, Responsibility, Familiarity, Flexibility, Simplicity, Craft, and Delight**. The familiar terms *clarity, deference, and harmony* are useful design shorthand, but should not be presented as the complete current list. [33] [2]

For a technical application, apply the principles as follows:

- **Hierarchy and clarity:** distinguish document navigation, the working model, selected-object properties, and transient feedback through placement, labels, typography, and grouping.
- **Harmony and consistency:** use consistent terminology and familiar system controls; do not make a warning, selection, or command mean different things in different editors.
- **Deference:** allow the drawing or schematic to remain the focus; show supporting tools when useful without hiding essential state.
- **Direct manipulation and feedback:** selecting, dragging, snapping, routing, or changing a parameter should visibly update the affected object and expose a predictable result; provide keyboard alternatives and an undoable action when feasible.
- **Progressive disclosure:** show common parameters first and expose advanced constraints on demand—not by hiding essential safety or error information. These are engineering applications of Apple’s principles and layout guidance, not a prescribed CAD layout. [33] [5]

Apple’s macOS guidance explicitly emphasizes large displays, comfortable density, resizable windows, full-screen use, shortcuts, and precision input. Its update log records the June 2026 principles reintroduction, September 9 layout update, and October 28 Mac touch-input update. The materials guidance describes Liquid Glass as a distinct functional layer for navigation and controls. Use current system components where available rather than inventing a glass treatment for every view. [38] [2] [11]

### 2. Windows, panes, chrome, and toolbars

**Engineering recommendation:** start with a leading project/navigation sidebar, central canvas, optional trailing selection inspector, and—only if the workflow needs one—an optional bottom output or console pane. Apple illustrates sidebar/canvas/inspector and describes adjacent pane relationships; it does **not** require the fourth pane. In fact, its macOS layout guidance cautions against placing controls or critical information at the bottom of a window because users may move that edge offscreen. If a console is at the bottom, make essential failures discoverable elsewhere and allow the console to be reopened. [1] [5]

For split views, Apple recommends reasonable minimum and maximum pane sizes, preserving a visible divider, allowing useful panes to hide, and providing multiple ways to reveal them. The preferred thin divider is **1 pt**, with thicker dividers appropriate when needed for visibility. Persistently highlight the navigation selection. Use `NSSplitViewController` or SwiftUI split views where suitable; the precise pane widths and persistence policy are product choices. Apple split views [1] [1] [39]

On macOS a toolbar sits in the window frame, below or integrated with the title bar. Keep frequent, context-relevant actions in deliberate groups; preserve system overflow and customization rather than crowding it. Every toolbar command also belongs in the menu bar because the toolbar can be hidden or customized. A segmented control groups related modes or actions; do not use one merely to pack unrelated commands together. Put a toolbar search field where users expect it and specify whether it searches the document, selection, or sidebar. Toolbars · Segmented controls · Search fields [7] [7] [40] [41]

For document windows, use the native represented URL and document-edited state rather than painting imitation chrome. `NSWindow.representedURL` enables the document’s title-bar representation; `isDocumentEdited` exposes edited state. Apple distinguishes autosaving from cases where autosave is disabled; do not assume a dirty dot is the right indicator for every document. [34] [42] [35]

## Layout, typography, color, and materials

### 3. Layout and typography

Apple recommends a clear visual hierarchy, alignment, consistent spacing, and grouping related content. Use system layout guides, margins, and safe areas; test when the window resizes, text changes, or the language and layout direction change. Use whitespace first, then inset groups, boxes, or separators where they improve comprehension. Avoid putting a border around every property. The source’s numeric TV grid specifications are **not** a macOS desktop grid. Define application spacing tokens and pane minimums, but label the values as your design system rather than Apple requirements. Apple layout · Boxes [5] [5] [43]

Use the system font and text styles for native UI: Apple identifies **SF Pro** as the macOS system font, and lists **13 pt** as the recommended default and **10 pt** as the recommended minimum. Use built-in styles such as body and headline instead of a different arbitrary size for every inspector row. These are legibility recommendations, not proof that 10 pt is readable for every user or display. Apple typography [4] [4] [4]

For coordinates, measurements, timestamps, or tables, use tabular/monospaced digits so changing numbers remain aligned; use a fixed-pitch font for code or netlists when appropriate. SwiftUI’s `monospacedDigit()`) changes digits without necessarily making all text monospaced. Preserve units and meaningful precision; right-align comparable numeric values. The latter are engineering recommendations. [44] [4]

Avoid truncating distinctive filenames, layer names, units, and error messages without a way to inspect the full value. Wrap or expand explanatory text and use layout guides to keep long passages readable; Apple does not prescribe one universal character count for desktop line length in the cited guidance. Support a product text-size/zoom strategy and high-DPI scaling. **Important:** Apple states that macOS does not support Dynamic Type; do not promise that the iOS Dynamic Type setting automatically scales a Mac app. Typography · Windows text scaling [4] [4] [45]

### 4. Semantic color, contrast, and materials

Use semantic AppKit colors for their intended jobs: `labelColor`, `secondaryLabelColor`, and `tertiaryLabelColor` for the appropriate text hierarchy; `windowBackgroundColor`, `controlBackgroundColor`, and `separatorColor` for their respective surfaces and separators; and `controlAccentColor` for accent. Choose adaptive system colors or appearance-specific assets for custom visuals. Do not treat a separator color as a text color or hard-code system RGB values. An app’s **error, warning, success, and destructive** tokens are product semantics; map them consistently to appropriate adaptive system colors and labels rather than claiming that “red” alone is a complete platform-defined error role. Apple color · AppKit UI element colors · AppKit standard colors [8] [8] [9]

Test light, dark, and increased-contrast variants, including user-selected accent colors and custom canvas colors. Pair status color with a text label, icon, shape, or pattern: a red net and a green net must remain distinguishable without color. Honor Differentiate Without Color where applicable. Apple accessibility · AppKit setting [46] [47]

**Contrast targets:** WCAG 2.2 AA specifies **4.5:1** for normal text and **3:1** for large text; AA non-text contrast is **3:1** for visual information needed to identify UI components and states, subject to the standard’s exceptions. AAA enhanced text contrast is **7:1** normal / **4.5:1** large. Apple’s Dark Mode guidance recommends at least 4.5:1 and striving for 7:1, particularly for small text. Measure actual foreground/background pairs in each appearance, including composited materials; do not infer passing contrast merely from using system colors. WCAG 2.2 [14] [15] [16] [48]

Use Liquid Glass or vibrancy for appropriate system-provided navigation/control layers, not as a translucent overlay that obscures circuit traces or labels. Apple distinguishes material variants, with the regular variant intended for broad legibility. Respect Reduce Transparency and Increase Contrast; for custom rendering provide an opaque, legible fallback and redraw when settings change. Apple materials · Reduce Transparency API [11] [49]

## Commands, dialogs, progress, and reversible workflows

### 5. Menus and keyboard discovery

On macOS, the conventional order, **when present**, is App, File, Edit, Format, View, app-specific menus, Window, Help. The App menu contains app-wide commands; File handles documents; Edit contains editing and Undo/Redo; View controls presentation; Window manages windows; Help provides help. Do not invent an empty Format or app-specific menu merely to fill the sequence. Apple states that an app using Help Book documentation gets a search field at the top of Help. Menu-command search is useful discovery; it is not a requirement to build a separate app-specific command palette. Apple menu bar [10] [10]

Use context menus for a small set of actions relevant to the selected object, not as the sole route to essential operations. A command palette can be a useful **engineering recommendation** for a large command set: search names and aliases, show shortcuts and unavailable-state explanations, and invoke the same commands as menus. It is not a universal Apple control requirement. [50] [7]

On Mac, use and display standard symbols: **⌘ Command, ⇧ Shift, ⌥ Option, ⌃ Control**. Standard examples include ⌘Z Undo, ⇧⌘Z Redo, ⌘F Find, ⌘W Close, ⌘Q Quit, and ⌘, Settings/Preferences. Do not commandeer operating-system shortcuts or reuse a familiar key for an unrelated action; support remapping for complex domain tools where practical. Apple keyboard guidance · Apple shortcut reference [25] [51]

### 6. Dialogs, pickers, and safe editing

Choose the least interruptive presentation that fits the task. A **sheet** is attached to a window and is suitable for a short task tied to that document; other app windows can remain usable. A **popover** is transient and contextual. An **inspector** is better for repeated property editing. An `NSAlert` can be a sheet **or** app-modal; “alert” does not automatically mean app-modal. Reserve app modality for cases that truly require it. Apple sheets · Popovers · `NSAlert` [12] [52] [53]

Write a concise, specific title describing the situation; add short informative text only when it helps. Prefer action labels such as **Delete**, **Replace**, or **Save** over ambiguous Yes/No or generic OK; Apple permits OK for a purely informational alert. Provide a safe Cancel for destructive actions. In a left-to-right macOS row, Cancel is typically leading and the default button is trailing; Return activates the default when present, and Escape or ⌘. can cancel when appropriate. Apple says not to make Cancel the default, and permits having no default when users should read carefully. Alerts · Buttons [3] [3] [13]

**Destructive-style nuance:** Apple recommends the destructive style when the destructive action was **not** deliberately chosen as the original action. Its example does not mark the confirmation of a deliberately chosen Empty Trash action as destructive. Do not turn “always make every destructive confirmation red” or “always separate it” into an Apple rule. As a product safety policy, still describe irreversible consequences, offer Cancel, and avoid a misleading default. Apple alerts [3]

Provide named actions such as “Undo Move Component” and “Redo Change Width,” including for inspector changes and multi-object operations. Avoid confirmations for routine undoable operations; explicitly warn before uncommon irreversible loss. Support autosave/recovery appropriate to the document model and expose edited state accurately; autosave is not a substitute for Undo. Use native `NSOpenPanel`, `NSSavePanel`, `NSColorPanel`, and `NSPrintPanel` where their tasks apply. Undo and redo · File management [3] [54] [55]

### 7. Progress and errors

Use a **determinate** indicator when meaningful completed and total work are known; use an **indeterminate** bar or spinner when they are not. Identify the operation and report progress truthfully—do not animate a fabricated percentage. If an operation can safely stop, provide Cancel and describe the resulting partial state. For long simulations or design-rule checks, an engineering-friendly pattern is a nonmodal job list with operation name, progress, cancellation state, and access to results. Apple progress indicators [17]

Validate parameters close to the field, preserving the input and explaining what to change—for example, “Track width must be at least 0.15 mm.” Use modal errors only when the user must make a decision before continuing; preserve recoverable work, identify the affected file or object, and offer an actionable next step. This is a cross-platform design recommendation consistent with Apple’s sparing-alert guidance and Microsoft’s dialog guidance. [3] [56]

## Cross-platform native behavior and accessibility

### 8. Accessibility requirements for the workspace

Expose each meaningful control and document object to the platform accessibility tree with an appropriate **name, role, current value/state, available actions, and contextual hint when needed**. Group related items logically. Announce changes such as selection, validation failure, task completion, and focus movement without flooding the screen reader. A meaningful accessible alternative to spatial manipulation might expose a component’s name, position, rotation, connections, and editable properties. Test with VoiceOver, Windows screen readers using UI Automation, and Linux screen readers using AT-SPI—not just an accessibility-tree dump. Apple VoiceOver criteria · Windows UI Automation · GTK accessibility [18] [57] [19]

Every essential workflow must be operable without a mouse: logical Tab/Shift-Tab sequence, visible focus indication, activation keys, arrow-key navigation within composite lists and toolbars where the platform control expects it, and a predictable escape route. For a web-based toolbar, the ARIA **roving tabindex** pattern uses one tab stop and arrow keys inside the group; use the equivalent native focus model in AppKit, WinUI, GTK, or Qt rather than literally adding HTML attributes to native controls. Do not trap focus in the viewport. Microsoft keyboard interactions · WAI-ARIA toolbar pattern · GNOME keyboard guidance [28] [58] [59]

Respect system preferences and changes at runtime where supported: Reduce Motion, Increase/High Contrast, Reduce Transparency, Differentiate Without Color, and user text/display scaling. These settings are not identical or uniformly available on every Linux desktop; test the actual host and provide accessible fallbacks. Windows desktop applications should be per-monitor DPI-aware; test moving a window between differently scaled monitors. Apple accessibility · Windows DPI guidance · XDG Settings portal [60] [49] [27] [26]

### 9. Platform comparison and integration choices

The table describes common native conventions, not universal guarantees. On Linux, toolkit, desktop, portal backend, configuration, and application style all matter.

| Concern | macOS: AppKit / SwiftUI | Windows: WinUI 3 / Fluent / Win32 | Linux: GTK4 / GNOME | Linux: Qt / KDE |
|---|---|---|---|---|
| **Widgets** | Prefer native AppKit/SwiftUI controls and system styles. | Use WinUI/Fluent or appropriate Win32 controls and system resources. | GTK4 and libadwaita follow GNOME conventions. | Qt Widgets/Quick with desktop-appropriate style; KDE Frameworks add KDE conventions. |
| **Window chrome** | System traffic-light controls; title bar and toolbar may be unified. | Native caption controls; retain drag regions and contrast/theme behavior when customizing the title bar. | GNOME header bar integrates controls, title and window actions; respect desktop configuration. | Native/compositor decorations and placement depend on desktop settings; do not hard-code a GNOME or Mac arrangement. |
| **Menus** | App menu bar at screen top. | Menu bar, when used, is typically at the top of the app window; command bars are also possible. | Common modern GNOME pattern uses a header-bar primary menu, not a mandatory global menu. | A traditional app menu bar above the toolbar is a documented desktop pattern; configuration can differ. |
| **Dialog actions** | Default trailing, Cancel typically leading in a horizontal left-to-right row. | Microsoft’s dialog guidance puts primary actions on the left and the safe/close action on the right. | Cancel precedes the affirmative action in left-to-right layouts. | Use `QDialogButtonBox` and the active platform style; Qt supports distinct KDE, GNOME, Windows, and Mac layouts. No universal Linux order. |
| **Modifier and shortcuts** | ⌘; ⌘, Settings, ⌘Z/⇧⌘Z Undo/Redo, ⌘Q Quit, ⌘W Close, ⌘F Find. | Usually Ctrl; Ctrl+Z/Ctrl+Y are common Undo/Redo, Ctrl+W Close, Ctrl+F Find; Alt+F4 closes a window. App settings and Quit shortcuts vary. | Ctrl; GNOME documents Ctrl+, Preferences, Ctrl+Z/Ctrl+Shift+Z Undo/Redo, Ctrl+Q Quit, Ctrl+W Close, Ctrl+F Find. | Use configurable `KStandardShortcut` defaults; KDE documents Ctrl+Shift+, for Preferences, Ctrl+Z/Ctrl+Shift+Z, Ctrl+Q, Ctrl+W, Ctrl+F. Do not hard-code user-customizable bindings. |
| **File, folder, color, print** | `NSOpenPanel`, `NSSavePanel`, `NSColorPanel`, `NSPrintPanel`. | Windows App SDK file/folder pickers; WinUI `ColorPicker` or Win32 common color dialog; native print flow via `PrintManager`. | `GtkFileDialog`, GTK color/print dialogs; use XDG file and print portals where appropriate, particularly in a sandbox. | `QFileDialog`, `QColorDialog`, `QPrintDialog`; native/backend integration depends on platform and configuration. Portals are available for sandbox integration. |
| **Theme and accessibility** | Semantic `NSColor`, appearance and accessibility settings; `NSAccessibility`/VoiceOver. | Theme and accent resources, contrast themes, text/DPI settings; UI Automation. | GTK settings / XDG Settings portal; GTK accessibility to AT-SPI2. | Qt style/palette and desktop settings; `QAccessibleInterface` and the relevant Linux accessibility bridge. |

**Sources for the matrix:** Apple toolbars, Apple shortcuts, Windows title bar, Windows menu bar, Windows dialogs, Windows pickers, GNOME header bars, GNOME dialogs, GNOME shortcuts, KDE layout, KDE standard shortcuts, Qt dialog button layout, GTK dialogs, and Qt accessibility. [7] [36] [6] [56] [23] [22] [25] [24] [31] [32] [61]

**Theme implementation detail:** Windows provides system theme/accent and contrast-theme resources; honor the user’s settings rather than drawing fixed white backgrounds. The XDG Settings portal defines color-scheme, accent, contrast, and reduced-motion settings, but backend and version support must be checked. File and print portals provide host-mediated access to those operations; they are not a universal replacement for every color picker or every desktop API. Windows theming · XDG file chooser · XDG print [62] [26] [29] [30]

**Custom/immediate-mode viewport.** A practical architecture is a native shell for menus, file dialogs, focus management, text fields, inspectors, and alerts, surrounding a GPU-rendered canvas. Keep a platform-neutral document/command model behind both. For every meaningful custom-drawn interactive object, implement or bridge an accessible counterpart with bounds, navigation, role, name, value, actions, focus, and update notifications. Native shell controls alone do not make the canvas accessible. Test keyboard selection, zoom/pan alternatives, screen-reader performance on large models, IME/text input, clipboard, theming, and DPI transitions. The Dear ImGui project describes its scope and limitations; do not assume an immediate-mode rendering backend automatically supplies native accessibility. Apple custom controls · Windows UI Automation providers · GTK accessibility [37] [21] [20] [19]

## Auditable acceptance checklist

The following are **proposed product acceptance criteria**, except where an external target is explicitly named. Test each supported macOS and Windows version and at least the GNOME/GTK and KDE/Qt configurations the product claims to support; record OS, toolkit, theme, scale, and assistive technology versions.

1. **Workspace and chrome — manual/automated:** At minimum and maximum supported window sizes, each visible pane remains usable, no essential command is clipped, dividers remain discoverable, and every hidden pane can be restored without resetting the workspace. On macOS verify a menu command for every toolbar command, including when the toolbar is hidden. Do not make a bottom console the only place a critical error appears. Apple split views · Toolbars [1] [7]
2. **Layout and text — screenshot plus manual:** At supported scales and long localized strings, no overlapping labels or clipped essential units; full truncated values are retrievable. On macOS audit against the HIG’s 13 pt recommended default and 10 pt recommended minimum, document any exceptions, and test readability rather than treating minimum size as a target. Move Windows between monitors at different DPI scales without blurred or misplaced controls. Typography · Windows DPI [4] [27]
3. **Appearance and contrast — automated sampling plus manual:** Test light, dark, and each supported increased/high-contrast mode. As the adopted WCAG AA baseline, measure normal text at **≥4.5:1**, qualifying large text at **≥3:1**, and required non-text UI indicators at **≥3:1**, applying the standard’s exceptions. Repeat for custom viewport labels and composited backgrounds. Separately report AAA target results. WCAG 2.2 [14] [15] [16]
4. **Color-independent state — manual:** In grayscale and with applicable Differentiate Without Color settings, identify every error, warning, selection, and required layer distinction using a noncolor cue. Test sample netlist/board documents containing multiple simultaneously visible states. Apple accessibility [47] [46]
5. **Commands and focus — automated enumeration plus manual:** From launch, complete representative create, edit, save, reopen, search, and quit workflows with keyboard only. Verify focus is visible, Tab order is logical, arrow keys work within composite controls, and focus is not trapped. Check standard bindings against OS-reserved shortcuts and expose custom bindings. Microsoft keyboard interactions · GNOME keyboard [28] [59]
6. **Screen readers — manual plus tree inspection:** With VoiceOver, a Windows UI Automation-based reader, and an AT-SPI reader, navigate the shell and a representative canvas. For each tested interactive element verify name, role, state/value, focus, available action, and relevant change announcement. Select and edit at least one canvas object without a mouse. Apple VoiceOver criteria · GTK accessibility [18] [19]
7. **Dialogs and recovery — automated plus manual:** On each platform verify native order and keyboard behavior for a representative save, delete, and overwrite prompt. On macOS verify default is trailing, Cancel is not default, and Escape cancels where appropriate. For every supported edit category, test named Undo and Redo; verify cancel/failed save preserves recoverable work. Apple alerts · Undo and redo [3]
8. **Progress and errors — automated plus manual:** Exercise a known-duration operation, unknown-duration operation, cancellation, invalid input, and a failed background job. Confirm truthful determinate/indeterminate state, a descriptive operation name, a reachable cancellation path when supported, actionable errors, and preserved input. Apple progress indicators · Alerts [17] [3]
9. **System integration — manual:** Change theme and relevant accessibility settings while the app is running; confirm custom surfaces update or document a version-specific limitation. Exercise native file/folder, color, and print flows; on sandboxed Linux verify portal-mediated file permissions and printing. XDG Settings · File chooser · Print [26] [29] [30]

## Synthesis

**Recommended architecture:** share the engineering document, command, undo, and rendering models; adapt the shell, menu placement, shortcuts, dialogs, theme resources, and accessibility bridge to each host. This balances **performance** in the canvas, **familiarity** in system interactions, and **safety** through reversible actions and clear feedback. Apple macOS guidance · Windows commanding [38] [63]

The principal tradeoff is that a cross-platform custom UI can look consistent across products while failing to respect native interaction and assistive technology. Conversely, native shell controls do not automatically expose a custom 3D model. Choose the hybrid approach only with a funded accessibility bridge and real assistive-technology testing. Keep desktop-specific differences—especially GNOME versus KDE button order and shortcuts—inside platform adapters, not a hard-coded universal layout. Qt dialog buttons · Apple custom controls · Windows UI Automation [22] [21] [20]

## References

1. *Split views | Apple Developer Documentation*. https://developer.apple.com/design/human-interface-guidelines/split-views
2. *What’s new - Design - Apple Developer*. https://developer.apple.com/design/whats-new/
3. *Alerts | Apple Developer Documentation*. https://developer.apple.com/design/human-interface-guidelines/alerts
4. *Typography | Apple Developer Documentation*. https://developer.apple.com/design/human-interface-guidelines/typography
5. *Layout | Apple Developer Documentation*. https://developer.apple.com/design/human-interface-guidelines/layout
6. *Menu flyout and menu bar - Windows apps | Microsoft Learn*. https://learn.microsoft.com/en-us/windows/apps/design/controls/menus
7. *Toolbars | Apple Developer Documentation*. https://developer.apple.com/design/human-interface-guidelines/toolbars
8. *Color | Apple Developer Documentation*. https://developer.apple.com/design/human-interface-guidelines/color
9. *Standard colors | Apple Developer Documentation*. https://developer.apple.com/documentation/appkit/standard-colors
10. *The menu bar | Apple Developer Documentation*. https://developer.apple.com/design/human-interface-guidelines/the-menu-bar
11. *Materials | Apple Developer Documentation*. https://developer.apple.com/design/human-interface-guidelines/materials
12. *Sheets | Apple Developer Documentation*. https://developer.apple.com/design/human-interface-guidelines/sheets
13. *Buttons | Apple Developer Documentation*. https://developer.apple.com/design/human-interface-guidelines/buttons
14. *How to Meet WCAG (Quickref Reference)*. https://www.w3.org/WAI/WCAG22/quickref?showtechniques=121%2C123
15. *How to Meet WCAG (Quickref Reference)*. https://www.w3.org/WAI/WCAG22/quickref?showtechniques=143&versions=2.1
16. *Web Content Accessibility Guidelines (WCAG) 2.2*. https://www.w3.org/TR/WCAG22?ce=20261019closer
17. *Progress indicators | Apple Developer Documentation*. https://developer.apple.com/design/human-interface-guidelines/progress-indicators
18. *VoiceOver evaluation criteria - Manage App Accessibility - App Store Connect - Help - Apple Developer*. https://developer.apple.com/help/app-store-connect/manage-app-accessibility/voiceover-evaluation-criteria
19. *Gtk – 4.0: Accessibility*. https://docs.gtk.org/gtk4//section-accessibility.html
20. *UI Automation Providers Overview - Win32 apps | Microsoft Learn*. https://learn.microsoft.com/en-us/windows/win32/winauto/uiauto-providersoverview
21. *Custom Controls | Apple Developer Documentation*. https://developer.apple.com/documentation/appkit/custom-controls
22. *QDialogButtonBox Class | Qt Widgets | Qt 6.12.1*. https://doc.qt.io/qt-6/qdialogbuttonbox.html
23. *Dialogs - GNOME Human Interface Guidelines*. https://developer.gnome.org/hig/patterns/feedback/dialogs.html
24. *KStandardShortcut Namespace | KConfig*. https://api.kde.org/kstandardshortcut.html
25. *Standard Keyboard Shortcuts - GNOME Human Interface Guidelines*. https://developer.gnome.org/hig/reference/keyboard
26. *Settings - XDG Desktop Portal*. https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.Settings.html
27. *High DPI Desktop Application Development on Windows - Win32 apps | Microsoft Learn*. https://learn.microsoft.com/windows/win32/hidpi/high-dpi-desktop-application-development-on-windows
28. *Keyboard interactions - Windows apps | Microsoft Learn*. https://learn.microsoft.com/en-us/windows/apps/design/input/keyboard-interactions
29. *File Chooser - XDG Desktop Portal*. https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.FileChooser.html
30. *Print - XDG Desktop Portal*. https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.Print.html
31. *Open files and folders with Windows App SDK pickers - Windows apps | Microsoft Learn*. https://learn.microsoft.com/en-us/windows/apps/develop/files/using-file-folder-pickers
32. *Gtk – 4.0: Dialogs*. https://docs.gtk.org/gtk4/section-dialogs.html
33. *Design principles | Apple Developer Documentation*. https://developer.apple.com/design/human-interface-guidelines/design-principles
34. *representedURL | Apple Developer Documentation*. https://developer.apple.com/documentation/appkit/nswindow/representedurl
35. *File management | Apple Developer Documentation*. https://developer.apple.com/design/human-interface-guidelines/file-management
36. *Windows app title bar - Windows apps | Microsoft Learn*. https://learn.microsoft.com/en-us/windows/apps/design/basics/titlebar-design
37. *GitHub - ocornut/imgui: Dear ImGui: Bloat-free Graphical User interface for C++ with minimal dependencies · GitHub*. https://github.com/ocornut/imgui?locale=zh_CN
38. *Designing for macOS | Apple Developer Documentation*. https://developer.apple.com/design/human-interface-guidelines/designing-for-macos
39. *NSSplitViewController | Apple Developer Documentation*. https://developer.apple.com/documentation/appkit/nssplitviewcontroller
40. *Segmented controls | Apple Developer Documentation*. https://developer.apple.com/design/human-interface-guidelines/components/selection-and-input/segmented-controls
41. *Search fields | Apple Developer Documentation*. https://developer.apple.com/design/human-interface-guidelines/search-fields
42. *isDocumentEdited | Apple Developer Documentation*. https://developer.apple.com/documentation/appkit/nswindow/isdocumentedited
43. *Boxes | Apple Developer Documentation*. https://developer.apple.com/design/human-interface-guidelines/boxes
44. *monospacedDigit() | Apple Developer Documentation*. https://developer.apple.com/documentation/swiftui/view/monospaceddigit()
45. *Text scaling - Windows apps | Microsoft Learn*. https://learn.microsoft.com/en-us/windows/apps/develop/input/text-scaling
46. *Accessibility | Apple Developer Documentation*. https://developer.apple.com/design/human-interface-guidelines/accessibility
47. *accessibilityDisplayShouldDifferentiateWithoutColor | Apple Developer Documentation*. https://developer.apple.com/documentation/appkit/nsworkspace/accessibilitydisplayshoulddifferentiatewithoutcolor
48. *Dark Mode | Apple Developer Documentation*. https://developer.apple.com/design/human-interface-guidelines/dark-mode
49. *accessibilityDisplayShouldReduceTransparency | Apple Developer Documentation*. https://developer.apple.com/documentation/appkit/nsworkspace/accessibilitydisplayshouldreducetransparency
50. *Menus | Apple Developer Documentation*. https://developer.apple.com/design/human-interface-guidelines/menus
51. *Mac keyboard shortcuts Apple Support https://support.apple.com › en-us*. https://support.apple.com/en-us/102650
52. *Popovers | Apple Developer Documentation*. https://developer.apple.com/design/human-interface-guidelines/popovers
53. *NSAlert | Apple Developer Documentation*. https://developer.apple.com/documentation/appkit/nsalert
54. *NSOpenPanel | Apple Developer Documentation*. https://developer.apple.com/documentation/appkit/nsopenpanel
55. *Windows, Panels, and Screens | Apple Developer Documentation*. https://developer.apple.com/documentation/appkit/windows-panels-and-screens
56. *Dialog controls - Windows apps | Microsoft Learn*. https://learn.microsoft.com/en-us/windows/apps/develop/ui/controls/dialogs-and-flyouts/dialogs
57. *UI Automation Overview - Win32 apps | Microsoft Learn*. https://learn.microsoft.com/en-us/windows/win32/winauto/uiauto-uiautomationoverview
58. *Toolbar Pattern | APG | WAI | W3C*. https://www.w3.org/WAI/ARIA/apg/patterns/toolbar
59. *Keyboard - GNOME Human Interface Guidelines*. https://developer.gnome.org/hig/guidelines/keyboard.html?highlight=mnemonic
60. *accessibilityDisplayShouldReduceMotion | Apple Developer Documentation*. https://developer.apple.com/documentation/appkit/nsworkspace/accessibilitydisplayshouldreducemotion
61. *Accessibility for QWidget Applications | Qt 6.12*. https://doc.qt.io/qt/accessible-qwidget.html
62. *Theming in Windows apps - Windows apps | Microsoft Learn*. https://learn.microsoft.com/en-us/windows/apps/develop/ui/theming
63. *Commanding basics - Windows apps | Microsoft Learn*. https://learn.microsoft.com/en-us/windows/apps/design/basics/commanding-basics
