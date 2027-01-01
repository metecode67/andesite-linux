sourceview = dependency('gtksourceview-5', version: '>= 5.10')
libm = meson.get_compiler('c').find_library('m')

app_sources = {
  'Calculator': ['andesite-calculator', files('calculator.c', 'calc.c'), [libm]],
  'Monitor': ['andesite-monitor', files('monitor.c', 'procs.c'), [libm]],
  'ImageViewer': ['andesite-image-viewer', files('viewer.c'), [libm]],
  'TextEditor': ['andesite-editor', files('editor.c'), [sourceview]],
}
foreach id, a : app_sources
  executable(a[0], a[1], dependencies: [andesite_dep] + a[2], install: true)
  install_data('org.andesite.' + id + '.desktop', install_dir: get_option('datadir') / 'applications')
endforeach

test('calculator', executable('test-calc', 'test-calc.c', 'calc.c', dependencies: gio + [libm]), protocol: 'tap')
test('monitor', executable('test-monitor', 'test-monitor.c', dependencies: [andesite_dep, libm]), protocol: 'tap')
test('procs', executable('test-procs', 'test-procs.c', 'procs.c', dependencies: gio), protocol: 'tap')
test('viewer cancelled loads', executable('test-viewer-load', 'test-viewer-load.c', dependencies: [andesite_dep, libm]), protocol: 'tap')

test('editor search scope', executable('test-editor-search', 'test-editor-search.c',
  dependencies: [andesite_dep, sourceview]), protocol: 'tap')
test('editor abandoned loads', executable('test-editor-load', 'test-editor-load.c',
  dependencies: [andesite_dep, sourceview]), protocol: 'tap')

# Use a private bus and display on development hosts. The distribution
# itself is Wayland-only and does not need X11 to build the editor.
if desktop_tests
  monitor_window_test = executable('test-monitor-window', 'test-monitor-window.c', 'procs.c', dependencies: [andesite_dep, libm])
  test('monitor-window', test_session, args: [monitor_window_test], timeout: 45,
       env: ['GSETTINGS_SCHEMA_DIR=' + meson.project_build_root() / 'data'])
  editor_test = executable('test-editor', 'test-editor.c', dependencies: [andesite_dep, sourceview])
  test('editor', test_session, args: [editor_test], timeout: 45)
  viewer_test = executable('test-viewer', 'test-viewer.c', dependencies: [andesite_dep, libm])
  test('viewer', test_session, args: [viewer_test], timeout: 45,
       env: ['GSETTINGS_SCHEMA_DIR=' + meson.project_build_root() / 'data'])
  calculator_test = executable('test-calculator', 'test-calculator.c', 'calc.c', dependencies: [andesite_dep, libm])
  test('calculator-ui', test_session, args: [calculator_test], timeout: 45)
endif
