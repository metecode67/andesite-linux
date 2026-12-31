executable('andesite-settings',
  'main.c', 'rows.c',
  'page-about.c', 'page-apps.c', 'page-bluetooth.c', 'page-display.c', 'page-input.c', 'page-language.c',
  'page-look.c', 'page-network.c', 'page-notifications.c', 'page-power.c', 'page-services.c', 'page-sound.c',
  'page-storage.c', 'page-taskbar.c', 'page-time.c', 'page-updates.c', 'page-users.c',
  dependencies: [andesite_dep, dependency('gtk4-wayland'), meson.get_compiler('c').find_library('m')],
  install: true)

test('settings local time', executable('test-local-time', 'test-local-time.c', dependencies: gio), protocol: 'tap')
if desktop_tests
  notifications_test = executable('test-notifications', 'test-notifications.c', 'page-notifications.c', 'rows.c',
    dependencies: [andesite_dep, meson.get_compiler('c').find_library('m')])
  test('notifications page', test_session, args: [notifications_test],
    env: ['GSETTINGS_SCHEMA_DIR=' + meson.project_build_root() / 'data', 'G_DEBUG=fatal-criticals'], timeout: 60)
endif
