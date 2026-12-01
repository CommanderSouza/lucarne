project('lucarne', 'c', 'cpp',
  version: '0.3.0',
  meson_version: '>=1.3',
  default_options: ['cpp_std=c++23', 'warning_level=2', 'buildtype=release'],
)

toolkit = subproject('luciole')
asset_install_dir = get_option('datadir') / 'lucarne' / 'assets'
subdir('assets/fonts')

conf = configuration_data()
conf.set_quoted('LUCARNE_VERSION', meson.project_version())
conf.set_quoted('LUCARNE_APP_ID', 'local.lucarne.Editor')
conf.set_quoted('LUCARNE_INSTALL_ASSETS_DIR', get_option('prefix') / asset_install_dir)
configure_file(output: 'lucarne_config.h', configuration: conf)

gio = dependency('gio-unix-2.0')
executable('lucarne',
  [
    'src/main.cpp',
    'src/editor.cpp',
    'src/editor_files.cpp',
    'src/editor_tabs.cpp',
    'src/editor_tools.cpp',
    'src/editor_extras.cpp',
    'src/text_tools.cpp',
    'src/session.cpp',
    'src/document.cpp',
    'src/clipboard.cpp',
    'src/palette.cpp',
  ],
  dependencies: [
    toolkit.get_variable('noctalia_ui_dep'),
    toolkit.get_variable('luciole_support_dep'),
    gio,
    dependency('fontconfig'),
    dependency('libportal'),
    dependency('threads'),
  ],
  install: true,
)

install_data('assets/local.lucarne.Editor.desktop',
  install_dir: get_option('datadir') / 'applications')
install_data('assets/local.lucarne.Editor.svg',
  install_dir: get_option('datadir') / 'icons/hicolor/scalable/apps')
install_data('assets/noctalia/colors.toml.tpl',
  install_dir: get_option('datadir') / 'lucarne' / 'noctalia')
install_data('LICENSE', toolkit.get_variable('luciole_license'),
  rename: ['LICENSE', 'LICENSE.luciole'],
  install_dir: get_option('datadir') / 'licenses/lucarne')

test('document round-trip and safe save', executable('document-test',
  ['tests/document.cpp', 'src/document.cpp'],
  include_directories: include_directories('src'),
  dependencies: gio,
))

test('session recovery and external revisions', executable('session-test',
  ['tests/session.cpp', 'src/session.cpp', 'src/document.cpp'],
  include_directories: include_directories('src'),
  dependencies: [gio, dependency('nlohmann_json'), dependency('threads')],
))
