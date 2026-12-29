core = static_library('opkcore',
  'opk.c', 'parse.c', 'info.c', 'check.c', 'device.c', 'diff.c', 'repack.c', 'library.c',
  dependencies: [glib, squashfuse])
core_dep = declare_dependency(link_with: core, dependencies: [glib, squashfuse],
  include_directories: include_directories('.'))

opktool = executable('opktool', 'opktool.c', dependencies: core_dep, install: true)
