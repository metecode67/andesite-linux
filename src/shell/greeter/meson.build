greeter_res = gnome.compile_resources('greeter-resources', 'greeter.gresource.xml', c_name: 'greeter')

executable('andesite-greeter', 'main.c', 'client.c', greeter_res,
  dependencies: [andesite_dep], install: true)

client_test = executable('test-client', 'test-client.c', 'client.c', dependencies: gio)
test('greeter client', client_test, timeout: 60)

if desktop_tests
  greeter_test = executable('test-greeter', 'test-greeter.c', dependencies: [andesite_dep])
  test('greeter', test_session, args: [greeter_test], timeout: 45)
endif

executable('gpu-check', 'gpu-check.c',
  dependencies: [dependency('egl'), dependency('glesv2'), dependency('gbm')],
  install: true, install_dir: get_option('prefix') / 'lib/andesite')

# The root helper needs only libc.
executable('andesite-sessiond', 'sessiond.c',
  dependencies: [meson.get_compiler('c').find_library('crypt', required: false)], install: true)

libdir = get_option('prefix') / 'lib'
install_data('greeter-session', 'greeter-session-run', install_dir: libdir / 'andesite', install_mode: 'rwxr-xr-x')
install_data('greeter.service', rename: 'greeter', install_dir: libdir / 'dinit.d')
install_data('greeter.tmpfiles', rename: 'greeter.conf', install_dir: libdir / 'tmpfiles.d')
install_subdir('labwc', install_dir: get_option('datadir') / 'andesite/greeter')
