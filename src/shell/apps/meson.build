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
