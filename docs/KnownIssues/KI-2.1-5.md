# KI-2.1-5: GLFW's Wayland backend has never been configured or built

- **Status:** Open
- **Area:** Vendor
- **Plan:** The Phase 10 gate builds it. Before the push, its release gate rebuilds the container runtime with
  `Scripts/Package.py`, which configures `linux-gcc-dist` with `-DOX_GLFW_WAYLAND=ON` in the Ubuntu 24.04 container
  (Design/Export.md §10; Arch D46, D116) when the user has installed rootless podman (Arch U3); at the push, from WP
  10.3, the first step of the `release-linux` CI job configures it the same way (`Scripts/Ci/Jobs.json`) in a container
  that installs the Wayland packages (`.github/workflows/ci.yml`, Arch §16.7). A failure is fixed at that gate (an
  orchestrator amendment of `Vendor/CMakeLists.txt`), and one in the CI job may instead be recorded in a `KI-10-<n>`
  file that the user accepts. This file closes when the job's configure and build steps have passed

## Problem
WP 2.1 configured, built and tested GLFW only without its Wayland backend. The dev box (openSUSE Tumbleweed) has no
Wayland development packages (no `wayland-scanner`, no pkg-config module `wayland-client` or `xkbcommon`), so
`OX_GLFW_WAYLAND=AUTO` resolved OFF in every preset (`GLFW: Wayland backend OFF (OX_GLFW_WAYLAND=AUTO)` in the configure
output), and `OX_GLFW_WAYLAND=ON` was configured only to see it fail at `Vendor/CMakeLists.txt:91` with the message
that names the missing packages. These steps have never run:
- the branch of `Vendor/CMakeLists.txt` that turns the backend on: `find_program` of `wayland-scanner`,
  `pkg_check_modules` of `wayland-client`, `wayland-cursor` and `wayland-egl` (≥ 0.2.7) and `xkbcommon` (≥ 0.5.0), then
  `GLFW_BUILD_WAYLAND=ON`;
- GLFW's own Wayland configuration (`Vendor/GLFW/src/CMakeLists.txt:67-108` and `:155-173`) with its nine
  `wayland-scanner` runs over `deps/wayland/*.xml` (`:87`, `:92`);
- the compilation of `wl_init.c`, `wl_monitor.c`, `wl_window.c` (`:54-58`) and of the generated protocol code, under
  `ox_vendor_silence_directory` like the rest of GLFW.

No CI job installs the Wayland packages before WP 10.3 either: `linux-gcc13`, `linux-clang` and `linux-asan` install
the X11 headers only (`.github/workflows/ci.yml`), as Arch §16.7 adds `libwayland-dev libxkbcommon-dev pkg-config` only
where Wayland is on. Reproduce on a Linux host with `libwayland-dev`, `libxkbcommon-dev` and `pkg-config` installed:

```
cmake --preset linux-gcc-debug -DOX_GLFW_WAYLAND=ON
cmake --build --preset linux-gcc-debug
```

## Impact
A Linux host with the Wayland development packages builds the backend by default (`AUTO`), on this unexercised path,
and the release gate's container runtime and release CI require it from Phase 10 (`ON`, Arch §3.2, Design/Export.md
§10); if it fails to configure or compile, those builds fail until it is fixed. Builds without the packages (the dev
box; the CI jobs before WP 10.3 install none), Windows and macOS compile none of it, and X11 serves Wayland sessions
through XWayland whenever `DISPLAY` is set (Arch D80). The backend's run-time behaviour is a separate item: the Wayland
smoke of `release-linux` from WP 12.3 (Arch D80, §18).

## Workaround
Configure with `-DOX_GLFW_WAYLAND=OFF` if the backend fails to configure or build; Linux builds then use X11, through
XWayland on a Wayland session (Arch D80).

## Resolution
None yet
