install_data('io.github.szymor.opkview.desktop', install_dir: get_option('datadir') / 'applications')
install_data('opkview.xml', install_dir: get_option('datadir') / 'mime' / 'packages')
configure_file(input: 'opkview.thumbnailer.in', output: 'opkview.thumbnailer',
  configuration: {'bindir': get_option('prefix') / get_option('bindir')},
  install: true, install_dir: get_option('datadir') / 'thumbnailers')
if meson.version().version_compare('>=0.64')
  import('gnome').post_install(update_desktop_database: true, update_mime_database: true)
endif
