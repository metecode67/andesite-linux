# WebKit is large: the browser is a package of its own, and is left out where the library is missing.
webkit = dependency('webkitgtk-6.0', version: '>= 2.44', required: false)
sqlite = dependency('sqlite3', required: false)
browser_test = executable('test-address', 'test-address.c', 'address.c', dependencies: gio)
test('address', browser_test)
if sqlite.found()
  store_test = executable('test-store', 'test-store.c', 'store.c', dependencies: gio + [sqlite])
  test('browser storage', store_test, protocol: 'tap')
endif
if webkit.found() and sqlite.found()
  browser_res = gnome.compile_resources('browser-resources', 'browser.gresource.xml', c_name: 'browser')
  browser_exe = executable('andesite-browser',
    'address.c', 'downloads.c', 'library.c', 'main.c', 'prefs.c', 'store.c', 'tab.c', 'window.c', browser_res,
    dependencies: [andesite_dep, webkit, sqlite], install: true)
  install_data('org.andesite.Browser.desktop', install_dir: get_option('datadir') / 'applications')
  download_test = executable('test-download-destination', 'test-download-destination.c', 'address.c',
    include_directories: include_directories('../lib'),
    dependencies: [gio, gtk, adw, webkit],
    link_args: ['-Wl,--wrap=g_get_user_special_dir', '-Wl,--wrap=g_file_test', '-Wl,--wrap=g_task_new',
                '-Wl,--wrap=webkit_download_set_allow_overwrite', '-Wl,--wrap=webkit_download_set_destination',
                '-Wl,--wrap=webkit_download_cancel', '-Wl,--wrap=webkit_download_get_received_data_length',
                '-Wl,--wrap=g_application_send_notification'])
  test('browser download destination', download_test, protocol: 'tap')
  if desktop_tests
    prefs_ui_test = executable('test-browser-prefs-ui', 'test-prefs-ui.c', 'prefs.c', 'tab.c', 'address.c',
      include_directories: include_directories('../lib'),
      dependencies: [gio, gtk, adw, webkit],
      link_args: ['-Wl,--wrap=g_app_info_get_default_for_uri_scheme', '-Wl,--wrap=g_app_info_get_default_for_type',
                  '-Wl,--wrap=g_app_info_set_as_default_for_type', '-Wl,--wrap=g_desktop_app_info_new',
                  '-Wl,--wrap=g_app_info_get_default_for_uri_scheme_async',
                  '-Wl,--wrap=g_app_info_launch_uris_async', '-Wl,--wrap=g_app_info_launch_uris'])
    test('browser prefs multiple windows', test_session, args: [prefs_ui_test, 'multi'])
    test('browser prefs closing initiating window', test_session, args: [prefs_ui_test, 'close-origin'])
    test('browser prefs closing last window', test_session, args: [prefs_ui_test, 'quit'])
    test('browser external links', test_session, args: [prefs_ui_test, 'external'])
    test('open file', test_session,
         args: ['python3', meson.current_source_dir() / 'test-open-file.py', browser_exe],
         env: ['GSETTINGS_SCHEMA_DIR=' + (meson.project_build_root() / 'data')],
         timeout: 60)
  endif
endif
