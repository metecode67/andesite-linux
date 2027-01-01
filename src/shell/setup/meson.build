setup_res = gnome.compile_resources('setup-resources', 'setup.gresource.xml', c_name: 'setup')
setup_common = static_library('setup-common', 'flow.c', 'choice.c', 'pages.c', 'account-names.c', setup_res, dependencies: [andesite_dep])

name_test = executable('test-account-names', 'test-account-names.c', 'account-names.c')
test('setup account names', name_test)

if desktop_tests
  page_test = executable('test-setup-pages', 'test-setup-pages.c', link_with: setup_common,
    dependencies: [andesite_dep], link_args: ['-Wl,--wrap=account_names_read'])
  test('setup pages', test_session, args: [page_test], env: ['G_DEBUG=fatal-criticals'], timeout: 60)
  close_test = executable('test-installer-close', 'test-installer-close.c', link_with: setup_common, dependencies: [andesite_dep])
  test('installer close request', test_session, args: [close_test], env: ['G_DEBUG=fatal-criticals'], timeout: 30)
  flow_test = executable('test-flow-announce', 'test-flow-announce.c', link_with: setup_common,
    dependencies: [andesite_dep], link_args: ['-Wl,--wrap=andesite_say'])
  test('setup first announcement', test_session, args: [flow_test],
    env: ['GSETTINGS_SCHEMA_DIR=' + meson.project_build_root() / 'data', 'G_DEBUG=fatal-criticals'], timeout: 30)
  choice_test = executable('test-choice', 'test-choice.c', link_with: setup_common,
    dependencies: [andesite_dep], link_args: ['-Wl,--wrap=g_timeout_add', '-Wl,--wrap=g_str_tokenize_and_fold'])
  test('setup choice', test_session, args: [choice_test], env: ['G_DEBUG=fatal-criticals'], timeout: 30)
  wifi_test = executable('test-assistant-wifi', 'test-assistant-wifi.c', '../greeter/client.c',
    link_with: setup_common, dependencies: [andesite_dep], link_args: ['-Wl,--wrap=andesite_call'])
  test('assistant wi-fi prompt', test_session, args: [wifi_test], env: ['G_DEBUG=fatal-criticals'], timeout: 30)
endif

executable('andesite-setup', 'assistant.c', '../greeter/client.c',
  link_with: setup_common, dependencies: [andesite_dep], install: true)
executable('andesite-installer', 'installer.c', link_with: setup_common, dependencies: [andesite_dep], install: true)
executable('andesite-welcome', 'welcome.c', link_with: setup_common, dependencies: [andesite_dep], install: true)

install_data('org.andesite.Installer.desktop', 'org.andesite.Welcome.desktop',
  install_dir: get_option('datadir') / 'applications')
# Greets the live session; it ends at once anywhere else.
install_data('org.andesite.Welcome.desktop', install_dir: get_option('sysconfdir') / 'xdg/autostart')
