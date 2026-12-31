setup_res = gnome.compile_resources('setup-resources', 'setup.gresource.xml', c_name: 'setup')
setup_common = static_library('setup-common', 'flow.c', 'choice.c', 'pages.c', setup_res, dependencies: [andesite_dep])

if desktop_tests
  page_test = executable('test-setup-pages', 'test-setup-pages.c', link_with: setup_common, dependencies: [andesite_dep])
  test('setup pages', test_session, args: [page_test], env: ['G_DEBUG=fatal-criticals'], timeout: 60)
  wifi_test = executable('test-assistant-wifi', 'test-assistant-wifi.c', '../greeter/client.c', link_with: setup_common, dependencies: [andesite_dep])
  test('assistant wi-fi prompt', test_session, args: [wifi_test], env: ['G_DEBUG=fatal-criticals'], timeout: 60)
endif

executable('andesite-setup', 'assistant.c', '../greeter/client.c',
  link_with: setup_common, dependencies: [andesite_dep], install: true)
executable('andesite-installer', 'installer.c', link_with: setup_common, dependencies: [andesite_dep], install: true)
executable('andesite-welcome', 'welcome.c', link_with: setup_common, dependencies: [andesite_dep], install: true)

install_data('org.andesite.Installer.desktop', 'org.andesite.Welcome.desktop',
  install_dir: get_option('datadir') / 'applications')
# Greets the live session; it ends at once anywhere else.
install_data('org.andesite.Welcome.desktop', install_dir: get_option('sysconfdir') / 'xdg/autostart')
