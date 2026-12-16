# Installation and Windows settings

## Build & run
- `build.bat` builds `build\Screenshotter.exe` (needs MSVC Build Tools). `build.bat test` runs the self-test.
- Install as `C:\Program Files\Screenshotter\Screenshotter.exe` with administrator-only write access for elevated hotkeys and logon startup. Development copies run without requesting elevation or registering startup. Both show a tray icon. Left-click the icon to take a screenshot; right-click it to Exit.

## Windows settings it changes
- `HKCU\Control Panel\Keyboard\PrintScreenKeyForSnippingEnabled = 0`. Windows 11 swallows PrtSc otherwise. Revert under Settings > Accessibility > Keyboard.
- Autostart: scheduled task `Screenshotter` (at logon, highest privileges). Remove with `schtasks /Delete /TN Screenshotter /F`. If you declined the UAC prompt, it uses `HKCU\Software\Microsoft\Windows\CurrentVersion\Run\Screenshotter` instead. Remove that with `reg delete HKCU\Software\Microsoft\Windows\CurrentVersion\Run /v Screenshotter /f`
