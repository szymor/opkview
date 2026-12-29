project('opkview', 'c', version: '2.0.0', license: 'LGPL-2.0-only',
  meson_version: '>=0.60',
  default_options: ['c_std=gnu11', 'warning_level=2', 'buildtype=minsize',
    'b_lto=true', 'b_ndebug=if-release', 'default_library=static'])

cc = meson.get_compiler('c')
add_project_arguments('-D_GNU_SOURCE', '-D_FILE_OFFSET_BITS=64',
  host_machine.system() == 'windows' ? ['-DUNICODE', '-D_UNICODE', '-D_WIN32_WINNT=0x0601', '-D__USE_MINGW_ANSI_STDIO=1'] : [],
  '-DOPKVIEW_VERSION="@0@"'.format(meson.project_version()),
  cc.get_supported_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers',
    '-ffunction-sections', '-fdata-sections', '-fno-asynchronous-unwind-tables'),
  language: 'c')
add_project_link_arguments(
  cc.get_supported_link_arguments('-Wl,--gc-sections', '-Wl,-O1'), language: 'c')

glib = dependency('gio-unix-2.0', version: '>=2.58',
  required: get_option('glib').disable_auto_if(host_machine.system() == 'windows'))
squashfuse = subproject('squashfuse').get_variable('squashfuse_dep')

subdir('src')
if gtk.found()
  subdir('data')
endif
subdir('tests')
