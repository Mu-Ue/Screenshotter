# Screenshotter

A tiny Print Screen replacement for Windows (C++, plain Win32). Idle RAM is about 1–2 MB, the exe is about 170 KB, and it has no dependencies.

## Build & run
- `build.bat` builds `build\Screenshotter.exe` (needs MSVC Build Tools). `build.bat test` runs the self-test.
- Install as `C:\Program Files\Screenshotter\Screenshotter.exe` with administrator-only write access for elevated hotkeys and logon startup. Development copies run without requesting elevation or registering startup. Both show a tray icon. Left-click the icon to take a screenshot; right-click it to Exit.

## Project layout
| File | Responsibility |
|---|---|
| `src/app.cpp` | Entry point: single instance, autostart, PrtSc hotkey, tray icon |
| `src/overlay.*` | Fullscreen overlay window: selection, resize/move, input, painting, clipboard |
| `src/toolbar.*` | Toolbar items, layout next to the selection, hit-testing, drawing |
| `src/canvas.*` | Captured image, pen and highlighter strokes, undo/redo |
| `src/save.*` | Ctrl+S: Save As dialog and PNG encoding |
| `src/capture.*` | Monitor capture (GDI) |
| `src/ui.*` | DPI scaling, fonts, GDI+ lifetime, drawing primitives |
| `src/geometry.h` | Pure rect math (selection, edge grabbing, resizing) |
| `src/palette.h` | The 6 colors and highlighter blends |
| `tests/selftest.cpp` | Self-test of geometry and toolbar logic (`build.bat test`) |

## Use
1. Press **PrtSc**. The monitor under the mouse freezes and dims.
2. **Drag** to select an area. A toolbar appears next to the selection.
3. Adjust: drag the **corners or sides** to resize, or drag **inside** to move (Select tool, `S`). Dragging outside starts a new selection.
4. Draw inside the selection with the **Pen** (`P`) or the **Highlighter** (`H`). The 6 colors (`1`–`6`: red, yellow, green, blue, white, black) work for both. On light content the highlighter works like a real marker: saturated color with crisp, readable text. On dark content it lays down a clearly visible color wash. White lightens; black darkens strongly. Highlighter strokes are translucent and unsafe for redaction.
5. **Ctrl+Z / Ctrl+Y** undo and redo strokes.
6. **Ctrl+C** or **Enter** copies the selection and closes. If another app holds the clipboard, it stays open, so nothing is lost. Screenshotter never plays a sound. **Ctrl+S** saves it as PNG: the Save As dialog opens in `Pictures\Screenshotter` (created if missing) with a timestamped name. Cancel to keep editing. **Esc** closes, even if you've clicked into another monitor or app in the meantime. **Right-click** clears the selection; a second right-click closes.

## Fullscreen games
Capture uses GDI (the composed desktop, read back by DWM), not DirectX: the app never loads the GPU driver. Borderless and "fullscreen-optimized" games are part of the composed desktop. Games in true exclusive fullscreen may come out black. Focus goes back to the game when the overlay closes.

## Performance
PrtSc to a fully painted overlay takes about 27–30 ms (2560x1440). About 13–17 ms of that is DWM copying the screen out. Idle: ~2 MB commit, 5 threads, ~140 handles.
- **Prepared at startup:** GDI+, the fonts and the overlay window. The window is reused and hidden between captures.
- **One screen image:** only the screenshot itself is kept full-size (14.7 MB at 2560x1440). Frames are composed in 256-row bands (2.6 MB), with dimming computed straight into the band, only for the pixels that changed. Repaints taller than one band start right after DWM samples the window, so it never shows a half-updated frame.
- **Smooth display:** the first frame is painted while the window is hidden from the compositor (cloaked), so you never see a partial frame. Later frames are composed off-screen.
- **Taskbar:** the overlay is marked `NonRudeHWND`, so the taskbar doesn't drop and pop back on a quick Esc.

## Windows settings it changes
- `HKCU\Control Panel\Keyboard\PrintScreenKeyForSnippingEnabled = 0`. Windows 11 swallows PrtSc otherwise. Revert under Settings > Accessibility > Keyboard.
- Autostart: scheduled task `Screenshotter` (at logon, highest privileges). Remove with `schtasks /Delete /TN Screenshotter /F`. If you declined the UAC prompt, it uses `HKCU\Software\Microsoft\Windows\CurrentVersion\Run\Screenshotter` instead. Remove that with `reg delete HKCU\Software\Microsoft\Windows\CurrentVersion\Run /v Screenshotter /f`

## Security
- Input whitelist: the overlay reacts only to the shortcuts listed above, with exactly those modifiers. Alt combos (including Alt+F4), F10, the Alt+Space system menu, character and IME input, and system commands are ignored. Mouse, touch and pen work normally.
- DLLs load only from System32 (`SetDefaultDllDirectories`, `/DEPENDENTLOADFLAG:0x800`).
- No DLL injection through global window hooks, AppInit_DLLs or Winsock LSPs (extension-point mitigation policy), so overlays like RivaTuner's don't load into Screenshotter. Injection by a program that writes into the process directly (same user) can't be blocked.
- Built with Control Flow Guard and CET shadow-stack compatibility.
- The installed copy runs elevated with one UAC prompt on first start, then a logon task starts it silently. The task is registered through the Task Scheduler API, never through a file in `%TEMP%` that other programs could swap, and only when it is missing or the exe moved. Without admin rights Windows doesn't send it PrtSc while an admin window like Task Manager has focus. An elevated logon task should point only to a binary and directory protected from replacement by unelevated users.
- Screenshots exist only in memory and on the clipboard, unless you save one with Ctrl+S.
