executable('andesite-settings',
  'main.c', 'rows.c',
  'page-about.c', 'page-apps.c', 'page-bluetooth.c', 'page-display.c', 'page-input.c', 'page-language.c',
  'page-look.c', 'page-network.c', 'page-notifications.c', 'page-power.c', 'page-services.c', 'page-sound.c',
  'page-storage.c', 'page-taskbar.c', 'page-time.c', 'page-updates.c', 'page-users.c',
  dependencies: [andesite_dep, dependency('gtk4-wayland'), meson.get_compiler('c').find_library('m')],
  install: true)

test('settings local time', executable('test-local-time', 'test-local-time.c', dependencies: gio), protocol: 'tap')

if desktop_tests
  about_focus_test = executable('test-about-focus', 'test-about-focus.c', 'page-about.c', 'rows.c',
    c_args: ['-Dandesite_watch=fixture_watch', '-Dandesite_get_string=fixture_string',
             '-Dandesite_get_int=fixture_int'],
    dependencies: [andesite_dep, meson.get_compiler('c').find_library('m')])
  test('settings device name focus', test_session, args: [about_focus_test], timeout: 45)
endif
