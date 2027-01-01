# The playground, a single page that has everything it needs inside. The engine
# is the same program as on the command line, and gets its files from the page

target_sources(jazz PRIVATE host.c)
target_link_options(jazz PRIVATE
  -sJSPI # Lets a script stand still, see worker.js
  -sMODULARIZE
  -sEXPORT_NAME=createJazz
  -sENVIRONMENT=web,worker,node
  -sINVOKE_RUN=0
  -sEXIT_RUNTIME # Prints what is left in the buffer of stdout
  -sEXPORTED_RUNTIME_METHODS=callMain,FS
  -sFORCE_FILESYSTEM
  -sSTACK_SIZE=8MB
  -sINITIAL_MEMORY=32MB
  -sALLOW_MEMORY_GROWTH
  -sMAXIMUM_MEMORY=1GB
  -sSINGLE_FILE
  -sSINGLE_FILE_BINARY_ENCODE=0) # CMake can't read the binary form

set(page ${PROJECT_BINARY_DIR}/site/index.html)
file(GLOB_RECURSE scripts CONFIGURE_DEPENDS
  ${PROJECT_SOURCE_DIR}/lib/*.jz ${PROJECT_SOURCE_DIR}/examples/*.jz)
add_custom_command(OUTPUT ${page}
  COMMAND ${CMAKE_COMMAND}
    -DENGINE=$<TARGET_FILE:jazz>
    -DROOT=${PROJECT_SOURCE_DIR}
    -DOUTPUT=${page}
    -P ${CMAKE_CURRENT_SOURCE_DIR}/bundle.cmake
  DEPENDS jazz bundle.cmake index.html page.js worker.js ${scripts}
  VERBATIM)
add_custom_target(playground ALL DEPENDS ${page})
