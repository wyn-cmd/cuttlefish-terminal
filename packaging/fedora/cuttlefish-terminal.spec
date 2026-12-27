%{!?pkg_version:%global pkg_version 0.7.1}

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
* Sun Dec 27 2026 wyn-cmd <wyn-cmd@users.noreply.github.com> - 0.7.1-1
- Initial Cuttlefish Terminal release.
