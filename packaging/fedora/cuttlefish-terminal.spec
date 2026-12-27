%{!?pkg_version:%global pkg_version 1.0}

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
BuildRequires:  cutefish-toolkit-devel
BuildRequires:  cutefish-ghostty-vt-devel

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
