project('luciole-ui', 'c', 'cpp', meson_version: '>=1.3', default_options: ['cpp_std=c++23'])

subdir('lib')

# Reuse Luciole's standalone polling and palette support, without its application targets.
luciole_support_dep = declare_dependency(
  dependencies: [dependency('tomlplusplus', version: '>=3.4')],
  include_directories: include_directories('src'),
  sources: files(
    'src/app/main_loop.cpp',
    'src/event_loop/glib_poll_source.cpp',
    'src/fs/xdg_dirs.cpp',
    'src/ui/palette_file.cpp',
  ),
)

luciole_fonts = {}
foreach name : ['noctalia-tabler.ttf', 'tabler.json', 'tabler-icons-license.txt']
  luciole_fonts += {name: files('lib/assets/fonts' / name)[0]}
endforeach
luciole_license = files('LICENSE')[0]

# The editor's paragraph index (visible-rows.patch), for Lucarne's tests.
luciole_paragraph_index_dep = declare_dependency(
  include_directories: include_directories('lib'),
  sources: files('lib/ui/controls/paragraph_index.cpp'),
)
