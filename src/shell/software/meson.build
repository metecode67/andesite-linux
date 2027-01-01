executable('andesite-software',
  'main.c', 'store.c', 'explore.c', 'details.c', 'updates.c', 'installed.c', 'foreign.c', 'appimage.c',
  dependencies: [andesite_dep],
  install: true)

if desktop_tests
  foreign_lists_test = executable('test-foreign-lists', 'test-foreign-lists.c', 'explore.c',
    dependencies: [andesite_dep])
  test('software foreign list lifecycle', test_session, args: [foreign_lists_test],
    env: ['GSETTINGS_SCHEMA_DIR=' + meson.project_build_root() / 'data', 'G_DEBUG=fatal-criticals'], timeout: 20)
endif
