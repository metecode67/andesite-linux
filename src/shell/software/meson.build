executable('andesite-software',
  'main.c', 'store.c', 'explore.c', 'details.c', 'updates.c', 'installed.c', 'foreign.c', 'appimage.c',
  dependencies: [andesite_dep],
  install: true)

if desktop_tests
  lists_test = executable('test-software-lists', 'test-lists.c', 'installed.c', 'updates.c',
    include_directories: include_directories('../lib'), dependencies: [gtk, adw])
  test('software lists', test_session, args: [lists_test], timeout: 30)
endif
