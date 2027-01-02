# Jazz itself only needs a C compiler
if not add_languages('cpp', native: false, required: false)
  warning('The tests need a C++ compiler, so they are left out')
  subdir_done()
endif

source = meson.project_source_root()
output = meson.current_build_dir()

# jz.h also works with C++11, and jz.hpp without exceptions and RTTI
tests = '-DTESTS="@0@"'.format(source / 'tests')
doctest_dep = subproject('doctest').get_variable('doctest_dep')
test('c_api', executable('c_api_test', 'c_api_test.cpp',
    cpp_args: tests,
    dependencies: [jazz_dep, doctest_dep],
    build_by_default: false,
    override_options: 'cpp_std=c++11'),
  workdir: source / 'lib')
test('cpp_api', executable('cpp_api_test', 'cpp_api_test.cpp',
    cpp_args: tests,
    dependencies: [jazz_dep, doctest_dep],
    build_by_default: false,
    override_options: ['cpp_eh=none', 'cpp_rtti=false', 'warning_level=2']),
  workdir: source / 'lib')
test('debug', executable('debug_test', 'debug_test.cpp',
  include_directories: internal,
  build_by_default: false,
  dependencies: [jazz_dep, doctest_dep, dependencies]))

options = {
  'protocol': 'tap',
  'depends': copies,
  'timeout': 300,
  'env': {
    'JAZZ': jazz.full_path(),
    'JAZZ_BUILD': meson.project_build_root(),
    'JAZZ_HOME': home,
    'JAZZ_LIBRARY': jz.full_path(),
    'JAZZ_LINK': system == 'windows' ? home / 'jazz.exe'
                                     : get_option('prefix') / get_option('bindir') / 'jazz',
    'JAZZ_SOURCE': source,
    'JAZZ_VERSION': meson.project_version(),
  },
}
runner = files('scripts.jz')
foreach name : ['run', 'fail', 'crash', 'packages', 'program']
  test(name, jazz,
    args: [runner, source / 'tests' / name, output / name],
    kwargs: options)
endforeach

# Packages with libraries. Some are ready, and jazz builds the others
if is_shared
  test('examples', jazz,
    args: [runner, source / 'examples', output / 'examples'],
    kwargs: options)

  libraries = []
  foreach name : ['ticket', 'missing_function', 'wrong_type', 'fails', 'fails_silently',
      'foreign_name', 'twice', 'depends']
    libraries += shared_module(name, 'native/library.c',
      c_args: '-DNAME=' + name,
      dependencies: jazz_dep.partial_dependency(
        compile_args: true,
        includes: true,
        links: system != 'darwin'), # There, it finds Jazz in the program
      build_by_default: false,
      gnu_symbol_visibility: 'hidden',
      name_prefix: '')
  endforeach
  test('native', jazz,
    args: [runner, source / 'tests' / 'native', output / 'native', libraries],
    kwargs: options)

  # These are slow, so they run at the same time. Their path is hard to quote
  foreach name : ['changes', 'mistakes', 'read_only', 'unavailable', 'versions']
    test('building ' + name, jazz,
      args: [runner, source / 'tests' / 'building' / name + '.jz', output / 'it\'s building' / name],
      kwargs: options)
  endforeach
endif
