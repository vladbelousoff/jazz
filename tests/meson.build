# Jazz itself only needs a C compiler
if not add_languages('cpp', native: false, required: false)
  warning('The tests need a C++ compiler, so they are left out')
  subdir_done()
endif

source = meson.project_source_root()
output = meson.current_build_dir()

# The APIs for C and C++, which find lib/*.jz in the working directory. jz.h
# also works with C++11, and jz.hpp without exceptions and RTTI
tests = '-DTESTS="@0@"'.format(source / 'tests')
doctest_dep = subproject('doctest').get_variable('doctest_dep')
test('c_api', executable('c_api_test', 'c_api_test.cpp',
    cpp_args: tests,
    dependencies: [jazz_dep, doctest_dep],
    override_options: 'cpp_std=c++11'),
  workdir: source / 'lib')
test('cpp_api', executable('cpp_api_test', 'cpp_api_test.cpp',
    cpp_args: tests,
    dependencies: [jazz_dep, doctest_dep],
    override_options: ['cpp_eh=none', 'cpp_rtti=false', 'warning_level=2']),
  workdir: source / 'lib')
test('debug', executable('debug_test', 'debug_test.cpp',
  include_directories: internal,
  dependencies: [jazz_dep, doctest_dep, dependencies]))

# The other tests are written in Jazz
options = {
  'protocol': 'tap',
  'depends': copies,
  'timeout': 300,
}
scripts = {
  'run': source / 'tests' / 'run',
  'fail': source / 'tests' / 'fail',
  'crash': source / 'tests' / 'crash',
  'packages': source / 'tests' / 'packages',
}
if is_shared
  scripts += {'examples': source / 'examples'}
endif
foreach name, directory : scripts
  test(name, jazz,
    args: [files('scripts.jz'), jazz.full_path(), directory, output / name],
    kwargs: options)
endforeach

version = cc.get_define('JZ_VERSION',
  prefix: '#include "jz.h"',
  include_directories: include).strip('"')
installed = [home / fs.name(jazz.full_path())]
if system != 'windows'
  installed += get_option('prefix') / get_option('bindir') / 'jazz'
endif
test('program', jazz,
  args: [files('program.jz'), jazz.full_path(), jz.full_path(), version, source,
    meson.project_build_root(), output / 'program', installed],
  kwargs: options)

# Packages with libraries. Some are ready, and jazz builds the others
if is_shared
  libraries = []
  foreach name : ['ticket', 'missing_function', 'wrong_type', 'fails', 'fails_silently',
      'foreign_name', 'twice', 'depends']
    libraries += shared_module(name, 'native/library.c',
      c_args: '-DNAME=' + name,
      dependencies: jazz_dep.partial_dependency(
        compile_args: true,
        includes: true,
        links: system != 'darwin'), # There, it finds Jazz in the program
      gnu_symbol_visibility: 'hidden',
      name_prefix: '')
  endforeach
  test('native', jazz,
    args: [files('scripts.jz'), jazz.full_path(), source / 'tests' / 'native',
      output / 'native', libraries],
    kwargs: options)
  foreach name : ['a mistake in the code', 'moved and changed', 'for another system',
      'without its library', 'for another version', 'read-only']
    test('package ' + name, jazz,
      args: [files('building.jz'), jazz.full_path(), source / 'tests' / 'native' / 'packages',
        output / 'building' / name, name],
      kwargs: options)
  endforeach
endif
