files_exe = executable('andesite-files',
  'main.c', 'window.c', 'view.c', 'jobs.c', 'ops.c', 'archive.c', 'thumbs.c', 'properties.c', 'prefs.c', 'name-sort.c',
  dependencies: [andesite_dep], install: true)

install_data('org.andesite.Files.desktop', install_dir: get_option('datadir') / 'applications')
configure_file(input: 'org.freedesktop.FileManager1.service.in', output: 'org.freedesktop.FileManager1.service',
  configuration: {'bindir': get_option('prefix') / get_option('bindir')},
  install: true, install_dir: get_option('datadir') / 'dbus-1/services')

test('file operations', executable('test-ops', 'test-ops.c', 'ops.c', dependencies: gio,
    link_args: ['-Wl,--wrap=g_cancellable_set_error_if_cancelled', '-Wl,--wrap=fsync', '-Wl,--wrap=dup', '-Wl,--wrap=utimensat']),
  protocol: 'tap', timeout: 300)
test('name sorting', executable('test-name-sort', 'test-name-sort.c', 'name-sort.c', dependencies: gio), protocol: 'tap')
if desktop_tests
  properties_test = executable('test-properties', 'test-properties.c', 'properties.c', dependencies: [andesite_dep])
  test('properties counting', test_session, args: [properties_test], env: ['G_DEBUG=fatal-criticals'], timeout: 45)
  jobs_test = executable('test-jobs', 'test-jobs.c', 'jobs.c', 'ops.c', dependencies: [andesite_dep])
  test('empty trash', test_session, args: [jobs_test], env: ['G_DEBUG=fatal-criticals'], timeout: 45)
  open_async_test = executable('test-open-async', 'test-open-async.c', 'jobs.c', 'ops.c', 'archive.c',
    'thumbs.c', 'properties.c', 'prefs.c', 'name-sort.c', dependencies: [andesite_dep],
    link_args: ['-Wl,--wrap=g_file_test', '-Wl,--wrap=g_file_query_info',
                '-Wl,--wrap=g_app_info_get_default_for_type', '-Wl,--wrap=g_app_info_launch_uris_async'])
  test('files open async', test_session, args: [open_async_test],
    env: ['G_DEBUG=fatal-criticals', 'GSETTINGS_SCHEMA_DIR=' + meson.project_build_root() / 'data'], timeout: 45)
endif

test('archive operations', executable('test-archive', 'test-archive.c', 'archive.c', 'ops.c', dependencies: gio),
  protocol: 'tap')
