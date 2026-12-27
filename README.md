# Lowatt

A terminal emulator for Cutefish made for battery life and performance: it
does as little CPU and GPU work as it can while staying quick to type and
scroll in. Lowatt is a fork of
[cutefish-terminal](https://github.com/cutefishos/terminal) by Reion Wong and
the CutefishOS contributors, and keeps its features and its look.

<img src="screenshots/terminal.png" alt="The terminal's window" width="897">

(The screenshot is cutefish-terminal's.)

## What differs from cutefish-terminal

- **An idle window sleeps.** After 10 seconds without typing or output the
  cursor stays solid and its timer stops; the next key or output starts it
  again. Blinking text keeps its own timer while it is on screen.
- **At most one update a frame.** Output that arrives faster than the screen
  refreshes is taken in once for each frame, not at every read.
- **Hidden tabs draw nothing.** They read their programs' output, and catch up
  when shown.
- **Smaller repaints.** A cursor blink repaints the cells around the cursor
  instead of its row, blinking text only the rows it is on.
- **Less work for each cell, link and title**, and no blur asked of the
  compositor behind an opaque window.

`tests/viewbench` measures this. Drawn headless in software at 1200x800,
against cutefish-terminal 3189cbd on the same machine:

| Workload | cutefish-terminal | Lowatt |
| --- | --- | --- |
| Focused and idle for 40 s | 67 wakeups | 19 wakeups, none after the cursor stops |
| Flood of output, 40 reads a frame | 1550 µs of CPU a frame | 1415 µs |
| Whole screen redrawn | 1341 µs | 1277 µs |
| Scrolling by a line | 1280 µs | 1266 µs |
| Typing | 178 µs | 178 µs |
| Output in a hidden tab | 151 µs | 149 µs |

Times are the median of three runs; differences of a few percent are within
the noise. So the saving is mostly in an idle window, with a smaller one under
heavy output. The GPU's work and battery life have not been measured. With a
steady cursor, the last frame of each workload is the same as
cutefish-terminal's, pixel for pixel.

It installs beside cutefish-terminal: the program is `lowatt`, with its own
settings in `~/.config/cutefish/lowatt.conf`.

## How it is built

The terminal's state, its parsing, scrollback, selection, search and input
encoding come from [libghostty-vt](https://github.com/ghostty-org/ghostty)
(MIT). The pty, the drawing on cutefish-toolkit and the windows are this
repository's own. `Terminal::promptClickInput` in `lib/terminal.cpp` ports
the click-to-move logic of Ghostty's `Screen.promptClickLine` and
`Surface.maybePromptClick` to libghostty-vt's C API.

## Dependencies

Lowatt is built on [cutefish-toolkit](https://github.com/cutefishos/cutefish-toolkit)
and libghostty-vt 1.0, linked statically; install both first. libghostty-vt
is found as the pkg-config module `cutefish-ghostty-vt`, which the Cutefish
package `cutefish-ghostty-vt-dev` provides.

Debian/Ubuntu Dependencies:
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

The history is cutefish-terminal's, so its later changes merge as usual:
```sh
git remote add upstream https://github.com/cutefishos/terminal.git
git fetch upstream
git merge upstream/main
```
The shell integration's file and variable names are left as they were to keep
such merges small.

## Open-source references

`lib/colorschemes.cpp` holds the published palettes of these themes, their
values taken over unchanged: [Catppuccin](https://github.com/catppuccin/catppuccin)
(MIT), [Dracula](https://github.com/dracula/dracula-theme) (MIT),
[Gruvbox](https://github.com/morhetz/gruvbox) (MIT), [Nord](https://github.com/nordtheme/nord)
(MIT, copyright 2016-present Sven Greb), Atom One Dark and One Light as
[iTerm2-Color-Schemes](https://github.com/mbadolato/iTerm2-Color-Schemes) gives them (MIT),
[Solarized](https://github.com/altercation/solarized) (MIT, copyright 2011 Ethan Schoonover),
[Tokyo Night](https://github.com/folke/tokyonight.nvim) (Apache-2.0, copyright Folke Lemaitre)
and [Tomorrow Night](https://github.com/chriskempson/tomorrow-theme) (MIT, copyright 2011 Chris Kempson).

The view's pointer, selection, paste, link, focus and cursor blink behaviour
(`lib/terminalview.cpp`, `lib/terminalviewinput.cpp`, `lib/terminalviewpaint.cpp`)
follows [Ghostty](https://github.com/ghostty-org/ghostty)'s `src/Surface.zig`
and its default configuration as of v1.4.0 (MIT): Shift+click extending the
selection, a double click taking a whole link, typing letting the selection
go, the wheel and alternate scroll mode under a program taking the mouse,
links shown with Control, focus reports with the held key released on focus
loss. The behaviour was reimplemented; the 600 ms cursor blink interval was
taken over unchanged. Unlike Ghostty's, the cursor
stops blinking after 10 seconds without activity.

`lib/links.cpp` matches links with Ghostty's default URL and path pattern
(`src/config/url.zig`, v1.4.0, MIT), taken over with one lookbehind
restructured for PCRE2; `tests/logic/links_test.cpp` runs that file's test
cases unchanged.

The shell integration in `shell-integration/` starts shells the way
Ghostty's (v1.4.0) does: bash in POSIX mode reading the script through
`ENV`, zsh through `ZDOTDIR`, fish through `XDG_DATA_DIRS`. The fish script
is adapted from Ghostty's `src/shell-integration/fish` (MIT, copyright 2024
Mitchell Hashimoto, Ghostty contributors); the bash and zsh scripts are this
repository's own.

## License

MIT; see [LICENSE](LICENSE).
