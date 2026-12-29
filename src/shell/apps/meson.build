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

# Use a private bus and display on development hosts. The distribution
# itself is Wayland-only and does not need X11 to build the editor.
xvfb = find_program('xvfb-run', required: false)
bus = find_program('dbus-run-session', required: false)
if xvfb.found() and bus.found() and find_program('xauth', required: false).found()
  editor_test = executable('test-editor', 'test-editor.c', dependencies: [andesite_dep, sourceview])
  test('editor', bus, args: ['--', xvfb.full_path(), '-a', editor_test],
    env: ['GTK_A11Y=none', 'GDK_BACKEND=x11', 'GSK_RENDERER=cairo', 'GSETTINGS_BACKEND=memory'],
    timeout: 45)
endif
