# ClipVault

English | [简体中文](README.zh-CN.md)

A clipboard vault for Windows, rebuilt on [CUI](https://yappologistic.github.io/CUI/):
the same idea as the WPF version, written in C99 and drawn by CUI's own renderer.
The whole app — window, fonts, icon, every control, both languages — is a **480 KB**
executable with no runtime and no dependencies. It draws on the CPU and settles
around **20 MB** of private memory, 32 MB of working set.

![ClipVault, dark](docs/shot-dark.png)

![ClipVault, light](docs/shot-light.png)

English and Simplified Chinese ship in the binary; the globe in the title bar, the
setting, or the palette switches between them, and the choice is remembered.

![ClipVault, in Chinese](docs/shot-zh.png)

## What it does

- Watches the Windows clipboard and keeps what you copy: text, links, code, colours,
  pictures and file lists.
- Classifies each clip (text / code / link / colour / picture / files) from its content,
  so the kinds in the sidebar are filters you can trust.
- Search across everything as you type. Pinned clips float above the rest.
- Preview pane: full text, syntax-friendly monospace for code, the picture itself,
  the colour swatch with its shades, the file paths.
- Copy a clip back with `Enter`. Delete with `Undo` in the toast.
- The preview's text is selectable: drag over it, double click a word, `Shift` click
  to extend what is already picked, `Ctrl A` for all of it, then `Ctrl C` copies just
  what you picked.
- Seven accents, light, dark or system theme, CJK fallback so copied Chinese,
  Japanese and Korean text is readable.
- English or Simplified Chinese throughout — including relative times such as
  "4 min ago" / "4 分钟前". First run follows the Windows UI language.

## Keyboard

| Key | Action |
|---|---|
| `Ctrl K` | Command palette |
| `Ctrl F` | Search |
| `↑` / `↓` | Move through the clips |
| `Enter` | Copy the selected clip back |
| `Ctrl C` | Copy the selected text (or the whole clip with nothing selected) |
| `Ctrl A` | Select the whole preview, while the pointer is over it |
| `Shift` + click | Extend the selection in the preview |
| `Ctrl P` | Pin or unpin |
| `Del` | Delete (with undo) |
| `Ctrl ,` | Settings |
| `Esc` | Clear the selection, then the search |

The palette also holds "Switch language"; `ClipVault.exe --lang zh` starts in Chinese
without touching the saved setting (`--lang en` for English).

## Run it

Windows 10/11 with Visual Studio 2022 (Desktop development with C++) and CMake 3.14+.

```sh
build.bat                 # fetch CUI if it is missing, configure, build, test
build.bat Debug           # the same in the Debug configuration
build.bat /clean /run     # from an empty build\ , then start the app
```

`build.bat` runs the four commands below and stops at the first failure. It keeps
`build\` for a fast rebuild, tells MSBuild not to inherit a POSIX shell's proxy
variables (that alone makes it die with MSB6001), and points at the right `.exe`
when it is done. Set `CUI_REPO` to fetch CUI from a mirror or a fork instead of
GitHub. Without a script, by hand:

```sh
git clone https://github.com/yappologistic/CUI.git vendor/CUI   # once
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
./build/Release/ClipVault.exe
```

`ClipVault.exe --demo` opens a second vault with sample clips, kept apart from yours.
`--settings` opens straight on the settings dialog.

Data lives in `%LOCALAPPDATA%\ClipVault`: `clips.db` (the vault) and `settings.ini`.
The WPF version's `clipvault.db` is left untouched.

## How it is put together

| File | What is in it |
|---|---|
| `src/app.c` | The UI: title bar, sidebar, virtualised list, preview pane, settings, palette |
| `src/clip_store.c` | The vault: record log on disk, de-duplication, the clip cap, classification, formatting |
| `src/i18n.c` | The two string tables; every visible string, including the printf formats |
| `src/text_view.c` | The preview's text layout: wrapping, character hit testing, selection |
| `src/clip_capture_win32.c` | Clipboard polling, DIB → RGBA thumbnails, the source app, platform paths, the system language |
| `src/main.c` | Arguments, then `clipvault_run` |
| `tests/test_store.c` | Store, de-duplication, persistence, cap and clear — no window involved |
| `build.bat` | Windows build: fetch CUI, configure, compile, test, optionally launch |
| `tools/make_icon.py` | Draws the icon and writes `assets/clipvault.ico`, seven sizes in one file |

A few decisions worth naming:

- **The window loop polls the clipboard sequence number.** Windows bumps a counter on
  every copy, so the idle app reads one integer four times a second and touches the
  clipboard only when something actually changed. `cui_request_wakeup` sets the tick.
- **The preview lays its own text out.** CUI draws text but cannot select it, so
  `text_view.c` wraps the body into display lines, turns a point into a character
  and a range back into rectangles; the pane paints it on a canvas. Tabs show as four
  spaces and CRLF as one break, while the copy keeps the original bytes.
- **The list is virtualised.** `cui_virtual_list` builds only the rows on screen, so a vault
  of 3,000 clips scrolls like a vault of ten.
- **Same text twice is a touch, not a row.** A clip is de-duplicated by content hash and
  moves to the top instead of accumulating; the file log is not rewritten for that.
- **Pictures are kept as 360 px thumbnails**, box-filtered on capture, stored as RGBA in the
  same record. Copying a 4K screenshot costs about 400 KB, not 30 MB.
- **The vault is an append-only log**, not SQLite. A record is
  `length + fixed header + text + source + thumbnail`; deletes, pins and clearing rewrite the
  file through a temporary one. Search is a case-insensitive scan of the in-memory clips,
  which stays under a millisecond for a full vault — the price is no FTS index, and no
  dependency to ship.
- **It draws with the CPU, on purpose.** The OpenGL path pulls the graphics vendor's driver
  and shader compiler into the process — 30 MB more private memory and 85 MB more working
  set on the machine this was written on — for a window that mostly sits still. CUI's
  software renderer redraws only what changed, so it keeps up, and resizing the window
  gives memory back instead of keeping a buffer per size. `CLIPVAULT_RENDERER=opengl`
  puts the GPU path back.
- **The 16 MB CJK font is read only when something needs it**: a Chinese interface, or a
  clip that actually holds CJK, kana or Hangul. `cv_text_has_cjk` answers that from the
  bytes, and an English vault of ASCII clips never opens the file.
- **The icon is drawn, not exported.** `tools/make_icon.py` describes the mark as rounded
  rectangles and samples every size from that description, so 16 px gets two thick lines
  rather than three hairlines that would smear into a grey band. It is resource **1**,
  because that is the number CUI's window class asks Windows for; `docs/icon.png` is the
  same drawing at 256 px.

The interface follows CUI's design rules: neutral surfaces, hairlines instead of shadows,
the accent spent on the selected row and the one primary button, 4 pt spacing, one motion
curve.
## Tests

```sh
ctest --test-dir build -C Release --output-on-failure
```

98 checks over the store, the string tables and the preview's text layout: classification,
formatting, de-duplication, pinning, the clip cap, delete and undo, pictures with both sizes,
clearing with pinned clips kept, the same moment in time rendering in both languages,
where a line wraps, which character a point lands on, what a selection copies, and which
bytes make the CJK font worth loading.

`tools/sample-clipboard.py` puts a gradient DIB on the clipboard so picture capture can be
tried without a screenshot tool.

## Not done yet

- No global hotkey and no tray icon: the window has to be open. Both need a Win32 hook
  that CUI does not wrap, so they were left for a second pass rather than half-done.
- Pictures can be previewed but not copied back to the clipboard (that needs a DIB encoder;
  the thumbnail RGBA is already there).
- The old WPF vault is not migrated. Same folder, different files.
