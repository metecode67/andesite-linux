executable('andesite-software',
  'main.c', 'store.c', 'explore.c', 'details.c', 'updates.c', 'installed.c', 'foreign.c', 'appimage.c',
  dependencies: [andesite_dep],
  install: true)

if desktop_tests
  updates_test = executable('test-updates', 'test-updates.c',
    include_directories: include_directories('../lib'), dependencies: [gio, gtk, adw])
  test('software updates error', test_session, args: [updates_test], timeout: 45)
endif
