style_res = gnome.compile_resources('andesite-resources',
  '../data/style/andesite.gresource.xml',
  source_dir: '../data/style', c_name: 'andesite')

# Sound: WirePlumber's library, optional.
wp = dependency('wireplumber-0.5', required: false)
if not wp.found()
  wp = dependency('wireplumber-0.4', required: false)
endif

andesite_lib = static_library('andesite',
  'app.c', 'audio.c', 'job.c', 'settings-index.c', 'style.c', 'system.c', 'util.c', style_res,
  c_args: wp.found() ? ['-DHAVE_WIREPLUMBER=' + wp.version().split('.')[1]] : [],
  dependencies: [gio, gtk, adw, wp])

andesite_dep = declare_dependency(
  include_directories: include_directories('.'),
  # Keep the resource constructor, which nothing refers to by name.
  link_whole: andesite_lib,
  dependencies: [gio, gtk, adw, wp])

audio_test = executable('test-audio', 'test-audio.c', dependencies: andesite_dep)
test('audio', audio_test)
