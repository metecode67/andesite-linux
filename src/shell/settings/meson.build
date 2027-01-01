executable('andesite-settings',
  'main.c', 'rows.c',
  'page-about.c', 'page-apps.c', 'page-bluetooth.c', 'page-display.c', 'page-input.c', 'page-language.c',
  'page-look.c', 'page-network.c', 'page-notifications.c', 'page-power.c', 'page-services.c', 'page-sound.c',
  'page-storage.c', 'page-taskbar.c', 'page-time.c', 'page-updates.c', 'page-users.c',
  dependencies: [andesite_dep, dependency('gtk4-wayland'), meson.get_compiler('c').find_library('m')],
  install: true)

test('settings local time', executable('test-local-time', 'test-local-time.c', dependencies: gio), protocol: 'tap')

if desktop_tests
  slider_ui_test = executable('test-slider-ui', 'test-slider-ui.c', 'rows.c',
    dependencies: [andesite_dep, meson.get_compiler('c').find_library('m')])
  test('settings slider keyfile', test_session, args: [slider_ui_test], timeout: 45,
       env: ['GSETTINGS_SCHEMA_DIR=' + meson.project_build_root() / 'data'])
endif
