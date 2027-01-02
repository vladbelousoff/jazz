project('jazz', 'c',
  version: '0.1.0',
  meson_version: '>=1.3.0',
  default_options: ['c_std=c17', 'cpp_std=c++20', 'b_ndebug=if-release'])

fs = import('fs')
cc = meson.get_compiler('c')
system = host_machine.system()
is_web = system == 'emscripten'
is_shared = get_option('default_library') != 'static' and not is_web

# The program looks for everything next to itself. On Windows, that is a directory
# in PATH. Elsewhere, only a link goes there
home = get_option('prefix')
if system != 'windows'
  home = home / 'jazz'
endif

copies = []
subdir('include')
include = include_directories('include')
internal = include_directories('src')
yyjson_dep = subproject('yyjson').get_variable('yyjson_dep')
dependencies = [
  yyjson_dep,
  cc.find_library('m', required: false),
  cc.find_library('dl', required: false),
]
if not is_web
  dependencies += dependency('threads')
endif

public_args = ['-DJZ_DEBUG=@0@'.format(get_option('buildtype') == 'debug' ? 1 : 0)]
args = public_args + ['-DJZ_SHARED=@0@'.format(is_shared ? 1 : 0)]
if system == 'windows'
  args += '-DWIN32_LEAN_AND_MEAN'
  dependencies += cc.find_library('ws2_32')
endif

# Otherwise GCC joins the jumps that jz_vm_loop keeps apart
vm = static_library('jz_vm', 'src/jz_vm.c',
  c_args: args + (cc.get_id() == 'gcc' ? ['-fno-gcse', '-fno-crossjumping'] : []),
  include_directories: include,
  dependencies: dependencies,
  gnu_symbol_visibility: 'hidden',
  pic: is_shared)

sources = files(
  'src/jz.c',
  'src/jz_arena.c',
  'src/jz_bytecode.c',
  'src/jz_check.c',
  'src/jz_compile.c',
  'src/jz_debug.c',
  'src/jz_decode.c',
  'src/jz_fs.c',
  'src/jz_grammar.c',
  'src/jz_host.c',
  'src/jz_lexer.c',
  'src/jz_library.c',
  'src/jz_liveness.c',
  'src/jz_log.c',
  'src/jz_manifest.c',
  'src/jz_math.c',
  'src/jz_memory.c',
  'src/jz_module.c',
  'src/jz_names.c',
  'src/jz_native.c',
  'src/jz_parser.c',
  'src/jz_process.c',
  'src/jz_report.c',
  is_web ? 'web/socket.c' : 'src/jz_socket.c',
  'src/jz_syntax.c',
  'src/jz_system.c',
  'src/jz_token.c',
  'src/jz_types.c',
  'src/jz_utf8.c',
  'src/jz_value.c',
  'src/jz_value_json.c',
)

jz_kwargs = {
  'c_args': args,
  'include_directories': [include, internal],
  'dependencies': dependencies,
  'objects': vm.extract_all_objects(recursive: false),
  'gnu_symbol_visibility': 'hidden',
}
if is_shared
  jz = shared_library('jz', sources,
    # Packages can have another yyjson
    link_args: cc.get_supported_link_arguments('-Wl,--exclude-libs,ALL'),
    install: not meson.is_subproject(),
    install_dir: home,
    kwargs: jz_kwargs)
else
  jz = static_library('jz', sources, kwargs: jz_kwargs)
endif

jazz_dep = declare_dependency(
  compile_args: public_args,
  include_directories: include,
  link_with: jz)
meson.override_dependency('jazz', jazz_dep)
if meson.is_subproject()
  subdir_done()
endif

jazz_sources = files('jazz.c', 'jazz_print.c')
if is_web
  subdir('web')
  subdir_done()
endif

jazz = executable('jazz', jazz_sources,
  dependencies: [jazz_dep, yyjson_dep],
  install: true,
  install_dir: home,
  install_rpath: system == 'darwin' ? '@executable_path' : '$ORIGIN')
if system != 'windows'
  install_symlink('jazz',
    install_dir: get_option('bindir'),
    pointing_to: '..' / 'jazz' / 'jazz')
endif

subdir('lib')
subdir('tests')
