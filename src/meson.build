core = static_library('opkcore',
  'opk.c', 'parse.c', 'info.c', 'check.c', 'device.c', 'diff.c', 'repack.c', 'write.c', 'library.c', 'ui.c',
  'plat_posix.c',
  dependencies: [glib, squashfuse])
core_dep = declare_dependency(link_with: core, dependencies: [glib, squashfuse],
  include_directories: include_directories('.'))

opktool = executable('opktool', 'opktool.c', dependencies: core_dep, install: true)

gtk = dependency('gtk+-3.0', version: '>=3.22', required: get_option('gui'))
if gtk.found()
  executable('opkview', 'main.c', 'viewer.c', 'edit.c', 'library_window.c', 'gui_util.c',
    dependencies: [core_dep, gtk], install: true)
  thumbnailer = executable('opkview-thumbnailer', 'thumbnailer.c',
    dependencies: [core_dep, dependency('gdk-pixbuf-2.0')], install: true)
endif
