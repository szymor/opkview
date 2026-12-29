mkelf = executable('mkelf', 'mkelf.c', build_by_default: false)
test('opktool', find_program('run.sh'), args: [opktool, mkelf] + (gtk.found() ? [thumbnailer] : []), timeout: 180)
# run by hand: fuzz SEED ROUNDS FILE...
executable('fuzz', 'fuzz.c', dependencies: core_dep, build_by_default: false)
