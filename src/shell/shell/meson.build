cc = meson.get_compiler('c')
wayland_client = dependency('wayland-client')
protocols_dep = dependency('wayland-protocols', version: '>= 1.32')
protocols_dir = protocols_dep.get_variable('pkgdatadir')
scanner = find_program(dependency('wayland-scanner', native: true).get_variable('wayland_scanner'))
scan_header = generator(scanner, output: '@BASENAME@-client.h', arguments: ['client-header', '@INPUT@', '@OUTPUT@'])
scan_code = generator(scanner, output: '@BASENAME@-code.c', arguments: ['private-code', '@INPUT@', '@OUTPUT@'])
proto_files = files(
  'protocols/wlr-foreign-toplevel-management-unstable-v1.xml',
  'protocols/wlr-gamma-control-unstable-v1.xml',
  'protocols/wlr-output-power-management-unstable-v1.xml',
  protocols_dir / 'staging/ext-idle-notify/ext-idle-notify-v1.xml',
  protocols_dir / 'staging/ext-foreign-toplevel-list/ext-foreign-toplevel-list-v1.xml')
proto_src = [scan_header.process(proto_files), scan_code.process(proto_files)]

shell_res = gnome.compile_resources('shell-resources', 'shell.gresource.xml', c_name: 'shell')

executable('andesite-shell',
  'main.c', 'apps.c', 'auth.c', '../apps/calc.c', 'center.c', 'desktop.c', 'idle.c', 'lock.c',
  'menubar.c', 'notify.c', 'osd.c', 'panel.c', 'power.c', 'quick.c', 'screenshot.c', 'screenshot-file.c', 'search.c', 'start.c', 'start-query.c', 'status.c',
  'taskbar.c', 'tray.c', 'watch.c', 'windows.c', 'wl.c',
  proto_src, shell_dbus, shell_res,
  # gtk4-layer-shell has to come before libwayland-client in the link order.
  dependencies: [dependency('gtk4-layer-shell-0'), andesite_dep, dependency('gtk4-wayland'), wayland_client,
    cc.find_library('m')],
  install: true)

executable('pkexec', 'pkexec.c', dependencies: gio + [dependency('xcb')], install: true)
executable('andesite-session', 'session.c', 'session-config.c', 'portal.c', dependencies: gio, install: true)
test('screenshot-file', executable('test-screenshot-file', 'test-screenshot-file.c', 'screenshot-file.c', dependencies: gio))
test('notify-timeout', executable('test-notify-timeout', 'test-notify-timeout.c', dependencies: gio))
test('portal', executable('test-portal', 'test-portal.c', 'portal.c', dependencies: gio))
test('calc', executable('test-calc', 'test-calc.c', '../apps/calc.c', dependencies: [gio, cc.find_library('m')]))
install_data('data/andesite.desktop', install_dir: get_option('datadir') / 'wayland-sessions')
install_data('data/andesite-mimeapps.list', install_dir: get_option('datadir') / 'applications')
install_data('data/xdg-open', install_dir: get_option('bindir'), install_mode: 'rwxr-xr-x')

if desktop_tests
  query_test = executable('test-start-query', 'test-start-query.c', 'start-query.c', dependencies: gtk)
  test('start-query', test_session, args: [query_test])
  quick_grid_test = executable('test-quick-grid', 'test-quick-grid.c', dependencies: gtk)
  test('quick grid', test_session, args: [quick_grid_test], timeout: 20, env: ['G_DEBUG=fatal-criticals'])
endif
