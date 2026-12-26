# Generated D-Bus code: `system_dbus` and `shell_dbus` are lists of sources.
system_dbus = gnome.gdbus_codegen('system-dbus',
  sources: files('dbus/org.andesite.System1.xml', 'dbus/org.andesite.System1.Job.xml'),
  interface_prefix: 'org.andesite.', namespace: 'Asd', autocleanup: 'all')
shell_dbus = gnome.gdbus_codegen('shell-dbus',
  sources: files('dbus/org.andesite.Shell1.xml'),
  interface_prefix: 'org.andesite.', namespace: 'Ash', autocleanup: 'all')

install_data('dbus/org.andesite.System1.xml', 'dbus/org.andesite.System1.Job.xml', 'dbus/org.andesite.Shell1.xml',
  install_dir: get_option('datadir') / 'dbus-1/interfaces')

if get_option('desktop')
  install_data('org.andesite.desktop.gschema.xml', install_dir: get_option('datadir') / 'glib-2.0/schemas')
  gnome.compile_schemas(build_by_default: true, depend_files: files('org.andesite.desktop.gschema.xml'))
  # Every program's .desktop file is in data/applications, named after its ID.
  install_subdir('applications', install_dir: get_option('datadir'), exclude_files: ['.keep'])
  subdir('icons')
endif
