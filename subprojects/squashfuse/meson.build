project('squashfuse', 'c', version: '0.6.6', license: 'BSD-2-Clause',
  default_options: ['c_std=gnu11', 'warning_level=0', 'default_library=static'])

cc = meson.get_compiler('c')
conf = configuration_data()
windows = host_machine.system() == 'windows'
# one .exe without DLLs
static = windows
deps = [dependency('zlib', static: static)]
conf.set('HAVE_ZLIB_H', 1)

# LZO is common in OPK files. The others are cheap to support when present.
foreach c : [
    ['lzo2', 'HAVE_LZO_LZO1X_H', get_option('lzo')],
    ['liblzma', 'HAVE_LZMA_H', false],
    ['liblz4', 'HAVE_LZ4_H', false],
    ['libzstd', 'HAVE_ZSTD_H', false],
  ]
  d = dependency(c[0], required: c[2], static: static)
  if d.found()
    conf.set(c[1], 1)
    deps += d
  endif
endforeach

if cc.has_header('asm/byteorder.h')
  conf.set('HAVE_ASM_BYTEORDER_H', 1)
endif
if cc.has_type('__le16', prefix: '#include <linux/types.h>')
  conf.set('HAVE_LINUX_TYPES_LE16', 1)
endif
configure_file(output: 'config.h', configuration: conf)

# Windows.h, win32.h and an empty replacement for the bundled inflater
includes = include_directories(windows ? ['.', 'windows'] : ['.'], is_system: true)

lib = static_library('squashfuse',
  'cache.c', 'decompress.c', 'dir.c', 'file.c', 'fs.c', 'nonstd-pread.c',
  'nonstd-stat.c', 'swap.c', 'table.c', 'xattr.c',
  c_args: ['-D_GNU_SOURCE'], dependencies: deps, include_directories: includes, pic: true)

squashfuse_dep = declare_dependency(link_with: lib, dependencies: deps,
  include_directories: includes)
