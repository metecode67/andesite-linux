executable('andesite-software',
  'main.c', 'store.c', 'explore.c', 'details.c', 'updates.c', 'installed.c',
  dependencies: [andesite_dep],
  install: true)

if desktop_tests
  file_page_test = executable('test-file-page', 'test-file-page.c', 'details.c', 'store.c',
    dependencies: andesite_dep)
  test('software-file-page', test_session,
    args: [file_page_test, meson.current_source_dir() / '../../../tests/mock/andesited-mock'],
    timeout: 45)
endif
