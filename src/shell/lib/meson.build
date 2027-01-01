style_res = gnome.compile_resources('andesite-resources',
  '../data/style/andesite.gresource.xml',
  source_dir: '../data/style', c_name: 'andesite')

# Sound: WirePlumber's library, optional.
wp = dependency('wireplumber-0.5', required: false)
if not wp.found()
  wp = dependency('wireplumber-0.4', required: false)
endif
audio_deps = wp.found() ? [wp, dependency('libpipewire-0.3')] : []

andesite_lib = static_library('andesite',
  'app.c', 'audio.c', 'job.c', 'settings-index.c', 'style.c', 'system.c', 'util.c', style_res,
  c_args: wp.found() ? ['-DHAVE_WIREPLUMBER=' + wp.version().split('.')[1]] : [],
  dependencies: [gio, gtk, adw, audio_deps])

andesite_dep = declare_dependency(
  include_directories: include_directories('.'),
  # Keep the resource constructor, which nothing refers to by name.
  link_whole: andesite_lib,
  dependencies: [gio, gtk, adw, audio_deps])

audio_test = executable('test-audio', 'test-audio.c', dependencies: andesite_dep)
test('audio', audio_test)

style_test = executable('test-style', 'test-style.c', dependencies: andesite_dep)
test('style', style_test)

if desktop_tests
  accent_controls = executable('test-accent-controls', 'test-accent-controls.c',
    dependencies: [andesite_dep, meson.get_compiler('c').find_library('m')])
  test('accent-controls', test_session, args: [accent_controls] + files('../shell/shell.css'),
    timeout: 60, env: ['GSETTINGS_SCHEMA_DIR=' + meson.project_build_root() / 'data'])
endif
