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
  test('open file', test_session,
       args: ['python3', meson.current_source_dir() / 'test-open-file.py', browser_exe],
       env: ['GSETTINGS_SCHEMA_DIR=' + (meson.project_build_root() / 'data')],
       timeout: 60)
endif
