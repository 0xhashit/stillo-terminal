<img src="docs/readme/icon.svg" width="96" height="96" alt="">

# Stillo Terminal

A VTE terminal with tabs, splits and saved layouts, an overview of every tab and pane, a command palette (Ctrl+Shift+P), themes and session restore. It needs only GTK 3 and VTE, so it runs without the Stillo desktop; with the desktop its options are in Settings > Terminal.

![Stillo Terminal](docs/readme/st-terminal.webp)

## Build and install

    meson setup build && meson compile -C build && meson test -C build
    makepkg -fi        # Arch and Manjaro: the stillo-terminal package

Part of [Stillo](https://github.com/0xhashit/stillo-desktop). The sources sit at `src/terminal`, the same path as in the desktop tree. The desktop keeps a copy of `clipboard-provider.[ch]`, which Settings shares; change both together.
