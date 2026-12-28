# Cuttlefish Terminal

A terminal emulator for Cutefish made for battery life and performance. It does as little CPU and GPU work as it can while staying quick to type and scroll in. Cuttlefish Terminal is a fork of [cutefish-terminal](https://github.com/cutefishos/terminal) by Reion Wong and the CutefishOS contributors, and keeps its features and its look.

<img src="screenshots/terminal.png" alt="The terminal's window" width="897">

(The screenshot is cutefish-terminal's.)

## Split view

Ctrl+Shift+E puts a terminal beside the active one and Ctrl+Shift+O one below it, each an even half. Both are in the right-click and View menus too. Drag the line between them to resize, double-click it for even halves again, and use Alt+arrows or a click to move. Ctrl+Shift+W closes the active one. Ctrl+Shift+X gives the active one the whole tab, and again puts the split back.

## What differs from cutefish-terminal

- **An idle window sleeps.** After 10 seconds without typing or output the cursor stays solid and its timer stops, and the next key or output starts it again. Blinking text keeps its own timer while it is on screen.
- **Output is drawn 20 times a second at most**, and 5 times in a window that is not active, since interactive programs redraw spinners far more often than anyone reads them. The terminals of a split share the cap and draw in the same frames. For half a second after a key, click or scroll there is no cap in the terminal used.
- **Streamed text draws once.** The input method hears where the cursor is once it rests, and its empty answers no longer repaint the whole window.
- **Hidden tabs draw nothing.** They read their programs' output, and catch up when shown.
- **Smaller repaints.** Only cells that look different are drawn again, however much of the screen a program writes anew. A cursor blink repaints the cells around the cursor instead of its row, blinking text only the rows it is on.
- **Less work for each cell, link and title**, and no blur asked of the compositor behind an opaque window.

Measured in a Cutefish session on Intel Raptor Lake-P graphics, against cutefish-terminal 3189cbd built the same way and given the same output. CPU and GPU time are the terminal's own, the median of three runs.

| Workload | cutefish-terminal | Cuttlefish Terminal |
| --- | --- | --- |
| Lines scrolling by for 18 s, CPU | 1750 ms | 890 ms |
| Lines scrolling by for 18 s, GPU | 312 ms | 160 ms |
| Whole screen redrawn 30 times a second for 14 s, CPU | 390 ms | 210 ms |
| Whole screen redrawn 30 times a second for 14 s, GPU | 113 ms | 80 ms |
| Idle for 20 s, times the process woke (two runs) | 131 and 166 | 1 and 2 |

The original's scrolling runs varied widely, from 940 to 2050 ms of CPU. Memory use is the same. The compositor's share and battery life have not been measured. The table predates the frame rate cap and the comparing of cells.

`tests/viewbench` compares the same work drawn headless in software, without the cap. Comparing cells took about 60% off the CPU time of scrolling and of whole screen redraws there, and left the last frames the same pixel for pixel.

It installs beside cutefish-terminal. The program is `cuttlefish-terminal`, with its own settings in `~/.config/cutefish/cuttlefish-terminal.conf`.

## How it is built

The terminal's state, its parsing, scrollback, selection, search and input encoding come from [libghostty-vt](https://github.com/ghostty-org/ghostty) (MIT). The pty, the drawing on cutefish-toolkit and the windows are this repository's own. `Terminal::promptClickInput` in `lib/terminal.cpp` ports the click-to-move logic of Ghostty's `Screen.promptClickLine` and `Surface.maybePromptClick` to libghostty-vt's C API.

## Dependencies

Cuttlefish Terminal is built on [cutefish-toolkit](https://github.com/cutefishos/cutefish-toolkit) and libghostty-vt 1.0, linked statically. Install both first. libghostty-vt is found as the pkg-config module `cutefish-ghostty-vt`, which the Cutefish package `cutefish-ghostty-vt-dev` provides.

Debian/Ubuntu Dependencies
```sh
sudo apt install cmake pkg-config libpcre2-dev libxkbcommon-dev
```

## Build and install
```sh
mkdir build
cd build
cmake -DCMAKE_INSTALL_PREFIX:PATH=/usr ..
make
sudo make install
```

## Taking in cutefish-terminal's changes

The history is cutefish-terminal's, so its later changes merge as usual.
```sh
git remote add upstream https://github.com/cutefishos/terminal.git
git fetch upstream
git merge upstream/main
```
The shell integration's file and variable names are left as they were to keep such merges small.

## Open-source references

`lib/colorschemes.cpp` holds the published palettes of these themes, their values taken over unchanged. [Catppuccin](https://github.com/catppuccin/catppuccin) (MIT), [Dracula](https://github.com/dracula/dracula-theme) (MIT), [Gruvbox](https://github.com/morhetz/gruvbox) (MIT), [Nord](https://github.com/nordtheme/nord) (MIT, copyright 2016-present Sven Greb), Atom One Dark and One Light as [iTerm2-Color-Schemes](https://github.com/mbadolato/iTerm2-Color-Schemes) gives them (MIT), [Solarized](https://github.com/altercation/solarized) (MIT, copyright 2011 Ethan Schoonover), [Tokyo Night](https://github.com/folke/tokyonight.nvim) (Apache-2.0, copyright Folke Lemaitre) and [Tomorrow Night](https://github.com/chriskempson/tomorrow-theme) (MIT, copyright 2011 Chris Kempson).

The view's pointer, selection, paste, link, focus and cursor blink behaviour (`lib/terminalview.cpp`, `lib/terminalviewinput.cpp`, `lib/terminalviewpaint.cpp`) follows [Ghostty](https://github.com/ghostty-org/ghostty)'s `src/Surface.zig` and its default configuration as of v1.4.0 (MIT). That includes Shift+click extending the selection, a double click taking a whole link, typing letting the selection go, the wheel and alternate scroll mode under a program taking the mouse, links shown with Control, and focus reports with the held key released on focus loss. The behaviour was reimplemented, and the 600 ms cursor blink interval was taken over unchanged. Unlike Ghostty's, the cursor stops blinking after 10 seconds without activity.

`lib/links.cpp` matches links with Ghostty's default URL and path pattern (`src/config/url.zig`, v1.4.0, MIT), taken over with one lookbehind restructured for PCRE2. `tests/logic/links_test.cpp` runs that file's test cases unchanged.

The shell integration in `shell-integration/` starts shells the way Ghostty's (v1.4.0) does. Bash runs in POSIX mode reading the script through `ENV`, zsh through `ZDOTDIR`, and fish through `XDG_DATA_DIRS`. The fish script is adapted from Ghostty's `src/shell-integration/fish` (MIT, copyright 2024 Mitchell Hashimoto, Ghostty contributors). The bash and zsh scripts are this repository's own.

## License

MIT, see [LICENSE](LICENSE).
