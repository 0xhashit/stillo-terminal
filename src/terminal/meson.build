# Stillo Terminal ships as its own package (stillo-terminal); see packaging/arch/PKGBUILD.
terminal_icons = get_option('datadir') / 'stillo-terminal' / 'icons'
executable('stillo-terminal',
  ['terminal.c', 'window.c', 'pane.c', 'layout.c', 'overlays.c', 'actions.c', 'themes.c', 'style.c',
   'clipboard-provider.c'],
  dependencies: [dependency('gtk+-3.0'), dependency('vte-2.91', version: '>=0.78'), dependency('gio-unix-2.0'),
                 dependency('wayland-client')],
  c_args: ['-DSTILLO_TERMINAL_ICONS="' + (get_option('prefix') / terminal_icons) + '"'],
  install: true)
install_data('org.stillo.Terminal.desktop', install_dir: get_option('datadir') / 'applications')
install_data('org.stillo.Terminal.svg', install_dir: get_option('datadir') / 'icons/hicolor/scalable/apps')
install_data('org.stillo.terminal.gschema.xml', install_dir: get_option('datadir') / 'glib-2.0' / 'schemas')
install_data('stillo-terminal-branch-symbolic.svg',
             install_dir: terminal_icons / 'hicolor' / 'scalable' / 'actions')
provider_test = executable('test-clipboard-provider', ['provider-test.c', 'clipboard-provider.c'],
  dependencies: [dependency('gtk+-3.0'), dependency('gio-unix-2.0')], build_by_default: false)
test('clipboard provider selection and argv', provider_test)
