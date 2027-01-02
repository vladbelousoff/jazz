project('raylib', 'c', version: '6.2', default_options: ['c_std=gnu11', 'warning_level=0'])

# Draws into memory without a window or a graphics card, and only in 2D
include = include_directories('src')
raylib_dep = declare_dependency(
  include_directories: include,
  link_with: static_library('raylib',
    'src/rcore.c', 'src/rshapes.c', 'src/rtext.c', 'src/rtextures.c',
    c_args: [
      '-DPLATFORM_MEMORY',
      '-DGRAPHICS_API_OPENGL_SOFTWARE',
      '-DRLSW_FRAMEBUFFER_OUTPUT_BGRA=0',
      '-DSUPPORT_MODULE_RAUDIO=0',
      '-DSUPPORT_MODULE_RMODELS=0',
      '-DSUPPORT_SCREEN_CAPTURE=0',
    ],
    include_directories: include))
