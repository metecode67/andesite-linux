setup_res = gnome.compile_resources('setup-resources', 'setup.gresource.xml', c_name: 'setup')
setup_common = static_library('setup-common', 'flow.c', 'choice.c', 'pages.c', setup_res, dependencies: [andesite_dep])

executable('andesite-setup', 'assistant.c', '../greeter/client.c',
  link_with: setup_common, dependencies: [andesite_dep], install: true)
executable('andesite-installer', 'installer.c', link_with: setup_common, dependencies: [andesite_dep], install: true)
executable('andesite-welcome', 'welcome.c', link_with: setup_common, dependencies: [andesite_dep], install: true)

install_data('org.andesite.Installer.desktop', 'org.andesite.Welcome.desktop',
  install_dir: get_option('datadir') / 'applications')
# Greets the live session; it ends at once anywhere else.
install_data('org.andesite.Welcome.desktop', install_dir: get_option('sysconfdir') / 'xdg/autostart')
