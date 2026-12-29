windows = host_machine.system() == 'windows'
sources = ['opk.c', 'parse.c', 'info.c', 'check.c', 'device.c', 'diff.c', 'repack.c', 'write.c',
  'library.c', 'ui.c', windows ? 'plat_win.c' : 'plat_posix.c']
core_args = []
if not glib.found()
  sources += 'glite.c'
  core_args = '-DOPK_GLITE'
endif
core = static_library('opkcore', sources, c_args: core_args, dependencies: [glib, squashfuse])
core_dep = declare_dependency(link_with: core, compile_args: core_args,
  dependencies: [glib, squashfuse], include_directories: include_directories('.'))

opktool = executable('opktool', 'opktool.c', dependencies: core_dep,
  link_args: windows ? ['-municode', '-static'] : [], install: true)

gtk = dependency('gtk+-3.0', version: '>=3.22',
  required: get_option('gui').disable_auto_if(windows or not glib.found()))
if gtk.found()
  executable('opkview', 'main.c', 'viewer.c', 'edit.c', 'library_window.c', 'gui_util.c',
    dependencies: [core_dep, gtk], install: true)
  thumbnailer = executable('opkview-thumbnailer', 'thumbnailer.c',
    dependencies: [core_dep, dependency('gdk-pixbuf-2.0')], install: true)
endif
