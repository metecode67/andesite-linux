executable('andesite-settings',
  'main.c', 'rows.c',
  'page-about.c', 'page-apps.c', 'page-bluetooth.c', 'page-display.c', 'page-input.c', 'page-language.c',
  'page-look.c', 'wallpaper-preview.c', 'page-network.c', 'page-notifications.c', 'page-power.c', 'page-services.c', 'page-sound.c',
  'page-storage.c', 'page-taskbar.c', 'page-time.c', 'page-updates.c', 'page-users.c',
  dependencies: [andesite_dep, dependency('gtk4-wayland'), dependency('libpng'), meson.get_compiler('c').find_library('m')],
  install: true)

test('wallpaper previews', executable('test-wallpaper-preview', 'test-wallpaper-preview.c',
  'wallpaper-preview.c', dependencies: [gio, dependency('gdk-pixbuf-2.0'), dependency('libpng')]), protocol: 'tap')

test('settings local time', executable('test-local-time', 'test-local-time.c', dependencies: gio), protocol: 'tap')

if desktop_tests
  wallpaper_ui_test = executable('test-wallpaper-ui', 'test-wallpaper-ui.c', 'wallpaper-preview.c', 'rows.c',
    dependencies: [andesite_dep, meson.get_compiler('c').find_library('m')])
  test('wallpaper selection without preview', test_session, args: [wallpaper_ui_test],
    env: ['GSETTINGS_SCHEMA_DIR=' + meson.project_build_root() / 'data'], timeout: 20)
endif

if desktop_tests
  long_lists_test = executable('test-long-lists', 'test-long-lists.c', 'rows.c', 'page-time.c', 'page-input.c', 'page-language.c',
    dependencies: [andesite_dep, meson.get_compiler('c').find_library('m')])
  test('settings long lists', test_session, args: [long_lists_test],
    env: ['GSETTINGS_SCHEMA_DIR=' + meson.project_build_root() / 'data', 'G_DEBUG=fatal-criticals'], timeout: 30)
endif

if desktop_tests
  notifications_test = executable('test-notifications', 'test-notifications.c', 'rows.c',
    dependencies: [andesite_dep, meson.get_compiler('c').find_library('m')])
  test('notifications page', test_session, args: [notifications_test],
    env: ['GSETTINGS_SCHEMA_DIR=' + meson.project_build_root() / 'data', 'G_DEBUG=fatal-criticals'], timeout: 60)
endif

if desktop_tests
  bluetooth_test = executable('test-bluetooth', 'test-bluetooth.c', 'page-bluetooth.c', 'rows.c',
    dependencies: [andesite_dep, meson.get_compiler('c').find_library('m')])
  test('settings bluetooth', test_session, args: [bluetooth_test],
    env: ['GSETTINGS_SCHEMA_DIR=' + meson.project_build_root() / 'data', 'G_DEBUG=fatal-criticals'], timeout: 60)
endif

if desktop_tests
  about_focus_test = executable('test-about-focus', 'test-about-focus.c', 'page-about.c', 'rows.c',
    c_args: ['-Dandesite_watch=fixture_watch', '-Dandesite_get_string=fixture_string',
             '-Dandesite_get_int=fixture_int'],
    dependencies: [andesite_dep, meson.get_compiler('c').find_library('m')])
  test('settings device name focus', test_session, args: [about_focus_test], timeout: 45)
endif

if desktop_tests
  slider_ui_test = executable('test-slider-ui', 'test-slider-ui.c', 'rows.c',
    dependencies: [andesite_dep, meson.get_compiler('c').find_library('m')])
  test('settings slider keyfile', test_session, args: [slider_ui_test], timeout: 45,
       env: ['GSETTINGS_SCHEMA_DIR=' + meson.project_build_root() / 'data'])
endif

if desktop_tests
  bluetooth_refresh_test = executable('test-bluetooth-refresh', 'test-bluetooth-refresh.c', 'rows.c',
    dependencies: [andesite_dep, meson.get_compiler('c').find_library('m')])
  test('settings bluetooth refresh', test_session, args: [bluetooth_refresh_test],
    env: ['G_DEBUG=fatal-criticals'], timeout: 30)
endif
