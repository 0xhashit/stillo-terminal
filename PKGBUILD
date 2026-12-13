# Builds stillo-terminal from this checkout:  makepkg -f
# Each build gets a date-based version, so pacman -U always treats it as an upgrade.
pkgname=stillo-terminal
pkgver=0.1.0
pkgrel=1
pkgdesc='Stillo Terminal: tabs, splits, layouts, an overview of tabs and panes, a command palette and session restore'
arch=('x86_64')
url='https://stillo.org'
license=('Apache-2.0')
depends=(gtk3 'vte3>=0.78' glib2 wayland)
makedepends=(meson ninja pkgconf gtk3 vte3 wayland)
optdepends=(
  'stillo: Settings > Terminal, and the clipboard history button'
  'inter-font: the font of the window around the text'
)
options=(!debug)

_tree="$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" 2>/dev/null && pwd)"
[[ -f "$_tree/meson.build" ]] || _tree="${startdir:-.}"

pkgver() {
  local base
  base=$(sed -n "s/^project('stillo-terminal', *'c', *version: *'\([^']*\)'.*/\1/p" "$_tree/meson.build")
  printf '%s.r%s' "${base:-0}" "$(date -u +%Y%m%d.%H%M%S)"
}

build() {
  meson setup "$srcdir/build" "$_tree" \
    --prefix /usr --libexecdir lib --sbindir bin \
    --buildtype plain --auto-features enabled --wrap-mode nodownload -D b_pie=true
  meson compile -C "$srcdir/build"
}

package() {
  meson install -C "$srcdir/build" --destdir "$pkgdir" --no-rebuild
  install -Dm644 "$_tree/NOTICE" "$pkgdir/usr/share/licenses/$pkgname/NOTICE"
}
