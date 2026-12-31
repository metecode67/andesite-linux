executable('andesite-software',
  'main.c', 'store.c', 'explore.c', 'details.c', 'updates.c', 'installed.c',
  dependencies: [andesite_dep],
  install: true)

# The native package's source archive contains src/shell only; the private
# mock daemon is available in a full repository checkout.
mock_daemon = meson.current_source_dir() / '../../../tests/mock/andesited-mock'
if desktop_tests and fs.exists(mock_daemon)
  # CI installs GI for the distribution's Python, not a tool-cache interpreter.
  mock_python = find_program('/usr/bin/python3', 'python3')
  file_page_test = executable('test-file-page', 'test-file-page.c', 'details.c', 'store.c',
    dependencies: andesite_dep)
  test('software-file-page', test_session,
    args: [file_page_test, mock_python.full_path(), mock_daemon],
    timeout: 45)
endif
