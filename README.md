<img src="docs/readme/icon.svg" width="96" height="96" alt="">

# Stillo Terminal

A VTE terminal with tabs, splits and saved layouts, an overview of every tab and pane, a command palette (Ctrl+Shift+P), colour themes and session restore. It needs only GTK 3 and VTE, so it runs without the Stillo desktop; with the desktop its options are in Settings > Terminal.

![Stillo Terminal](docs/readme/st-terminal.webp)

## Install

Add Stillo's signed package repository once ([steps on stillo.org](https://stillo.org/packages.html)), then install the package. On Arch Linux or Manjaro:

    sudo pacman -S stillo-terminal

On Ubuntu 24.04, Ubuntu 26.04 or Debian 13 (64-bit PCs):

    sudo apt install stillo-terminal

[Stillo Linux](https://github.com/0xhashit/stillo-linux) comes with it.

## Build from source

    meson setup build && meson compile -C build && meson test -C build
    makepkg -fi

The desktop keeps a copy of `src/terminal/clipboard-provider.[ch]`, which Settings shares; change both together.

## License

Apache-2.0, see [LICENSE](LICENSE) and [NOTICE](NOTICE).

Part of [Stillo](https://github.com/0xhashit/stillo-desktop). The sources sit at `src/terminal`, the same path as in the full Stillo tree, so `stillo-linux/tools/assemble-tree` can lay every repository back into one tree.
