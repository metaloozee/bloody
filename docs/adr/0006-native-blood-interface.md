# ADR 0006 · The desktop is written in Blood

**Status.** Proposed, December 2026. Changes the toolkit under the interface that [ADR 0001](0001-conversation-first-interface.md) describes.

## Context

The desktop drew its window with GTK 3 from about 4,000 lines of C, and Blood code told that C what to show. Every change crossed the boundary between them. Blood ships its own toolkit, `pkg/ui`, which draws on the GPU and is written for Blood programs.

## Decision

1. **The window is a Blood program on `ui` and `ui.app`.** State, layout, drawing and input are in `apps/desktop/*.blood`.
2. **C stays only for what Blood can’t reach.** `host.c` embeds the icons and fonts, formats dates, finds fonts for other scripts, follows the desktop’s color scheme and animation setting, and draws the pointer and handles the window’s frame where a Wayland desktop doesn’t.
3. **The look stays the same.** [08](../specs/08-interface.md) still decides it. Where `pkg/ui` can’t do something, the specification says what happens instead.
4. **The renderer is pinned.** `pkg/ui` needs wgpu-native 29, which distributions don’t package. The Makefile downloads one release and checks its hash, and `make install` puts the library beside the program.

## Consequences

- The build needs Clang 19 and, the first time, the network. Running the window needs a Vulkan driver.
- Under Wayland, `pkg/ui` leaves the pointer and the title bar to the compositor. WSLg supports neither and GNOME doesn’t draw title bars, so there Bloody does it. `pkg/ui` doesn’t share its connection, so `host.c` defines `wl_display_connect` and `wl_proxy_add_listener` in front of libwayland’s to learn of the connection and the window. A new version of `pkg/ui` has to be checked against that.
- The window has square corners and no shadow of its own. Its buttons are always on the right, whatever side the desktop prefers.
- Where the desktop draws the title bar, the window doesn’t remember that it was maximized.
- On Linux, `pkg/ui` has no screen reader support and no input method under Wayland. People who depend on either can’t use this version fully.
- `pkg/ui` wraps and measures text itself but has no scroll position to read or set, and one fallback font. The desktop has its own scrolling areas, text fields and line breaking, and picks a font for each script. A line that mixes left-to-right and right-to-left scripts keeps the order of its parts as typed.
- Color emoji show only when the system has a font that draws them in one color.

## Alternatives considered

- **Open through X11 on WSLg and GNOME.** That gives a pointer and a title bar. Without the title bar, Weston, which WSLg is built on, counts a shadow margin as part of the window and resizes it 64 px too far.
- **Keep GTK 3.** It has accessibility and input methods, but most of the desktop stays in C.
- **Use the native text field and scroll view of `pkg/ui`.** The conversation has to stay at its end, return to its place and select text across lines, which they can’t do on Linux today.
