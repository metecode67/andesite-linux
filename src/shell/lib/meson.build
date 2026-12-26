style_res = gnome.compile_resources('andesite-resources',
  '../data/style/andesite.gresource.xml',
  source_dir: '../data/style', c_name: 'andesite')

andesite_lib = static_library('andesite',
  'app.c', 'job.c', 'style.c', 'system.c', 'util.c', style_res,
  dependencies: [gio, gtk, adw])

andesite_dep = declare_dependency(
  include_directories: include_directories('.'),
  # Keep the resource constructor, which nothing refers to by name.
  link_whole: andesite_lib,
  dependencies: [gio, gtk, adw])
