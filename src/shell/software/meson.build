executable('andesite-software',
  'main.c', 'store.c', 'explore.c', 'details.c', 'updates.c', 'installed.c', 'foreign.c', 'appimage.c',
  dependencies: [andesite_dep],
  install: true)

store_test = executable('test-store', 'test-store.c', include_directories: include_directories('../lib'),
  dependencies: [gio, gtk, adw])
test('software store pending', store_test)

if desktop_tests
  test('software store pending GTK', test_session, args: [store_test, '--gtk'],
    env: ['G_DEBUG=fatal-criticals'], timeout: 20)
endif
