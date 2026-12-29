%{!?pkg_version:%global pkg_version 0.8.3}

Name:           cuttlefish-terminal
Version:        %{pkg_version}
Release:        1%{?dist}
Summary:        Terminal emulator for Cutefish focused on battery life and performance

License:        MIT
URL:            https://github.com/wyn-cmd/cuttlefish-terminal
Source0:        %{name}-%{version}.tar.gz

BuildRequires:  cmake
BuildRequires:  ninja-build
BuildRequires:  gcc-c++
BuildRequires:  gettext
BuildRequires:  pkgconfig(libpcre2-8)
BuildRequires:  pkgconfig(xkbcommon)
BuildRequires:  cutefish-toolkit

Requires:       curl

%description
Cuttlefish Terminal is a fork of cutefish-terminal that reduces idle wakeups,
CPU usage, and GPU work while staying responsive for typing and scrolling.

%prep
%autosetup -n %{name}-%{version}

%build
%cmake -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
%cmake_build

%install
%cmake_install

%files
%license LICENSE
%doc README.md
%{_bindir}/cuttlefish-terminal
%{_datadir}/applications/cuttlefish-terminal.desktop
%{_datadir}/cuttlefish-terminal/
%{_datadir}/locale/*/LC_MESSAGES/cuttlefish-terminal.mo

%changelog
* Tue Dec 29 2026 wyn-cmd <wyn-cmd@users.noreply.github.com> - 0.8.3-1
- Allow half-point font size steps in settings, zoom overlay, and window zoom.
- Skip rebuilding color scheme state when only font size or opacity changes.
- Avoid header relayouts on window focus changes when the title text is unchanged.
- Stop cursor and text blink timers immediately when a window loses activation.
- Skip drawing link underlines outside the current paint clip rectangles.
- Reuse the foreground process group lookup when updating session titles.
- Clean up duplicate title update and blinking row damage helpers.

* Mon Dec 28 2026 wyn-cmd <wyn-cmd@users.noreply.github.com> - 0.8.2-1
- Shorten the post-input output pacing grace window from 500 ms to 120 ms.
- Relax session title and foreground polling when the window is inactive.
- Stop session title and foreground polling on inactive split panes.
- Pace unfocused split panes at the inactive frame interval and delay waiting timers on focus loss.
- Pause blinking text on unfocused split panes and stop pending input method timers on hide or focus loss.
- Repaint only the active pane border edges when switching focus between split panes.
- Cache wide box-drawing shapes instead of rebuilding them on every draw.

* Mon Dec 28 2026 wyn-cmd <wyn-cmd@users.noreply.github.com> - 0.8.1-1
- Share output frame pacing across split panes so they redraw in the same frames.
- Shorten the pending output timer when a shorter frame interval is requested.
- Skip redundant grapheme buffer reads and row-cells styling lookups during paint and diff.
- Use memcmp for palette diffs and color.argb() when sorting glyph runs.
- Avoid per-frame heap allocations during preedit rendering and redundant link hover repaints.

* Mon Dec 28 2026 wyn-cmd <wyn-cmd@users.noreply.github.com> - 0.8.0-1
- Add split panes with resizing, maximization, and keyboard focus navigation.
- Cap output frame rate and repaint only cells whose appearance changed.
- Defer input method cursor updates and relax title polling while hidden.
- Keep narrow box-drawing cache intact when drawing wide characters.

* Mon Dec 28 2026 wyn-cmd <wyn-cmd@users.noreply.github.com> - 0.7.3-1
- Show the app version in the About dialog.
- Defer render updates while the window is hidden and cache tab titles to cut /proc reads.
- Batch interleaved glyph runs per row and remove duplicate text blink timer updates.

* Mon Dec 28 2026 wyn-cmd <wyn-cmd@users.noreply.github.com> - 0.7.2-1
- Defer startup update check and reduce idle wakeups and paint allocations.
- Avoid buffer memmove on partial PTY writes.

* Sun Dec 27 2026 wyn-cmd <wyn-cmd@users.noreply.github.com> - 0.7.1-1
- Initial Cuttlefish Terminal release.
