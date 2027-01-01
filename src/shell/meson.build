project('andesite-shell', 'c',
  version: '1.0',
  license: 'MIT',
  meson_version: '>= 1.0',
  default_options: ['c_std=gnu11', 'warning_level=2', 'buildtype=debugoptimized'])

add_project_arguments(
  '-D_GNU_SOURCE',
  '-Wno-unused-parameter', '-Wno-missing-field-initializers',
  '-Werror=implicit-function-declaration', '-Werror=incompatible-pointer-types',
  '-DANDESITE_VERSION="@0@"'.format(meson.project_version()),
  '-DANDESITE_DATADIR="@0@"'.format(get_option('prefix') / get_option('datadir')),
  language: 'c')

gnome = import('gnome')
fs = import('fs')
top_inc = include_directories('.')

# The daemon needs only GLib; everything else is graphical.
gio = [dependency('gio-2.0', version: '>= 2.76'), dependency('gio-unix-2.0')]

subdir('data')
if fs.exists('daemon/meson.build') and get_option('daemon')
  subdir('daemon')
endif

if get_option('desktop')
  gtk = dependency('gtk4', version: '>= 4.14')
  adw = dependency('libadwaita-1', version: '>= 1.5')
  test_session = find_program('test-session')
  desktop_tests = (find_program('xvfb-run', required: false).found() and
                   find_program('dbus-run-session', required: false).found() and
                   find_program('xauth', required: false).found())
  # Settings and the session configuration files are independent of the compositor.
  session_config_test = executable('test-session-config', 'shell/test-session-config.c', 'shell/session-config.c', dependencies: gio)
  test('session-config', session_config_test,
       env: ['GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir() / 'data'])
  session_theme_test = executable('test-session-theme', 'shell/test-session-theme.c', dependencies: gio)
  test('session-theme', session_theme_test,
       env: ['GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir() / 'data'])
  test('session-theme automatic startup', session_theme_test, args: ['--auto'],
       env: ['GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir() / 'data'])
  test('session-theme boundary during refresh', session_theme_test, args: ['--boundary-between'],
       env: ['GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir() / 'data'])
  test('session-theme boundary after writing', session_theme_test, args: ['--boundary-after'],
       env: ['GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir() / 'data'])
  session_gpu_test = executable('test-session-gpu', 'shell/test-session-gpu.c', dependencies: gio)
  test('session-gpu', session_gpu_test, env: ['GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir() / 'data'])
  subdir('lib')
  foreach d : get_option('parts')
    if fs.exists(d / 'meson.build')
      subdir(d)
    endif
  endforeach
endif
