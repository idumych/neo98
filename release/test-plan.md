# Test plan: Neo98 (VitruvianOS)

Neo98 runs a Windows 98 the user supplies. Never put Windows files, the
product key or screenshots that show it into git, CI or a release.

## Fixtures

- A Windows 98 SE drive C: that Neo98's setup made (here the Linux build's
  `build/win98-c`), copied into the VM's home folder as `~/win98-c`. It stays
  in the VM.
- No network fixture.

## Fresh state

`rm -rf ~/config/settings/Neo98` (settings and `machine-path`) before the first
launch; the setup assistant must appear.

## Feature checks

Start Neo98 from a Terminal on the V\OS desktop, or over SSH with the
session's environment, with `NEO98_TRACE_CPU=1` and its output in
`/tmp/neo98.log` (`dist/V/evidence/vos-app.log`, `vos-arm64-app.log`).
The arm64 .deb runs in an emulated arm64 VM (QEMU TCG): allow minutes per step,
and note the timings.

### setup
Steps: first launch with no settings. The window "Set up Neo98" appears. Type
the path of `~/win98-c` into "Source:" (or "Choose an existing folder…"), click
"Start".
PASS when: the setup window shows "Using the Windows 98 folder", Neo98 restarts
into the Windows 98 desktop and `~/config/settings/Neo98/machine-path` names the
folder.

### desktop
PASS when: OCR of the window shows the Windows taskbar's "Start" button
(`vos-screen.txt`), and the menu bar's File, Edit, Machine, View, Drives,
Network, Window, Help.

### cpu-engine
PASS when, amd64: the app log has `CPU engine=native` (the direct engine) and no
`engine=unicorn` line. arm64: the app log has `CPU engine=fex purpose=win32-process`
(FEXCore) and no `engine=unicorn purpose=win32-process` line; Unicorn may appear
only for 16-bit code (`purpose=16-bit-code-in-win32-process`, `win16-process`,
the DOS window's `dos-ui`).

### dos-prompt
Steps: Start ▸ Programs ▸ MS-DOS Prompt; type `ver` and Enter.
PASS when: OCR shows "Windows 98" in the DOS window.

### clipboard
Steps: in Notepad type "hello from vos", select all, Ctrl+C; on V\OS read the
clipboard (`vos-clipboard.txt`). Then put "back from vos" on V\OS's clipboard,
paste into Notepad with Ctrl+V.
PASS when: `vos-clipboard.txt` has "hello from vos" and OCR of Notepad shows
"back from vos".

### seamless
Steps: View ▸ Seamless (Ctrl+Shift+S): Windows programs become V\OS windows;
close every Windows window; Neo98 leaves seamless mode by itself.
PASS when: screenshots show Notepad as its own window without the Windows
desktop, and after closing it the Neo98 window with the Windows desktop again.

### settings
Steps: File ▸ Settings…, change a setting (Pause when focus is lost), quit,
start again.
PASS when: `~/config/settings/Neo98/settings.ini` holds the change and the menu
shows it after the restart.

### sound
With the VM's audio captured (`AUDIO=wav`), play the Windows start sound
(Windows startup or Control Panel ▸ Sounds ▸ Play).
PASS when: the captured WAV grows with non-silent samples.
