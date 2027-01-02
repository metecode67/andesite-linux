cc = meson.get_compiler('c')
crypt_dep = dependency('libcrypt', required: false)
if not crypt_dep.found() and not cc.has_function('crypt_r', prefix: '#include <crypt.h>')
  crypt_dep = cc.find_library('crypt') # musl has it in the C library
endif

executable('andesited',
  'main.c', 'util.c', 'auth.c', 'host.c', 'power.c', 'network.c', 'users.c', 'packages.c', 'services.c', 'storage.c', 'programs.c',
  system_dbus,
  dependencies: gio + [dependency('libudev'), crypt_dep, cc.find_library('m', required: false)],
  install: true, install_dir: get_option('libexecdir'))

libexec = get_option('prefix') / get_option('libexecdir')
conf = configuration_data({'libexecdir': libexec})
install_data('org.andesite.System1.conf', install_dir: get_option('datadir') / 'dbus-1/system.d')
configure_file(input: 'org.andesite.System1.service.in', output: 'org.andesite.System1.service', configuration: conf,
  install_dir: get_option('datadir') / 'dbus-1/system-services')
# Not `andesited` in the build directory: that is the program.
service = configure_file(input: 'andesited.dinit.in', output: 'andesited.dinit', configuration: conf)
install_data(service, rename: 'andesited', install_dir: 'lib/dinit.d', install_mode: 'rw-r--r--')
