executable('andesite-settings',
  'main.c', 'rows.c',
  'page-about.c', 'page-apps.c', 'page-bluetooth.c', 'page-display.c', 'page-input.c', 'page-language.c',
  'page-look.c', 'page-network.c', 'page-notifications.c', 'page-power.c', 'page-services.c', 'page-sound.c',
  'page-storage.c', 'page-taskbar.c', 'page-time.c', 'page-updates.c', 'page-users.c',
  dependencies: [andesite_dep, dependency('gtk4-wayland'), meson.get_compiler('c').find_library('m')],
  install: true)

test('settings local time', executable('test-local-time', 'test-local-time.c', dependencies: gio), protocol: 'tap')

if desktop_tests
  long_lists_test = executable('test-long-lists', 'test-long-lists.c', 'rows.c', 'page-time.c', 'page-input.c', 'page-language.c',
    dependencies: [andesite_dep, meson.get_compiler('c').find_library('m')])
  test('settings long lists', test_session, args: [long_lists_test],
    env: ['GSETTINGS_SCHEMA_DIR=' + meson.project_build_root() / 'data', 'G_DEBUG=fatal-criticals'], timeout: 30)
endif
