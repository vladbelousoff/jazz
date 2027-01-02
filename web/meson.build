# The playground, a single page that has everything it needs inside. The engine
# is the same program as on the command line, and gets its files from the page
add_languages('cpp', native: false)
raylib_dep = subproject('raylib').get_variable('raylib_dep')
engine = executable('jazz', jazz_sources, 'host.c', 'raylib.cpp',
  dependencies: [jazz_dep, yyjson_dep, raylib_dep],
  link_args: [
    '-sJSPI', # Lets a script stand still, see worker.js
    '-sMODULARIZE',
    '-sEXPORT_NAME=createJazz',
    '-sENVIRONMENT=web,worker,node',
    '-sINVOKE_RUN=0',
    '-sEXIT_RUNTIME', # Prints what is left in the buffer of stdout
    '-sEXPORTED_RUNTIME_METHODS=callMain,FS',
    '-sFORCE_FILESYSTEM',
    '-sSTACK_SIZE=8MB',
    '-sINITIAL_MEMORY=32MB',
    '-sALLOW_MEMORY_GROWTH',
    '-sMAXIMUM_MEMORY=1GB',
    '-sSINGLE_FILE',
    '-sSINGLE_FILE_BINARY_ENCODE=0', # HTML changes some characters of the binary form
  ])

# A Jazz script puts it together, so this needs Jazz for this computer too
root = meson.project_source_root()
custom_target('playground',
  output: 'index.html',
  input: ['bundle.jz', engine],
  command: [find_program('jazz', dirs: root / 'build'), '@INPUT@', root, '@OUTPUT@'],
  depend_files: ['index.html', 'page.js', 'worker.js'],
  build_by_default: true,
  build_always_stale: true) # The library and the examples can change too
