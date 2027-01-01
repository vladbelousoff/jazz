# Puts the engine, the library and the examples into index.html

# HTML can't escape anything inside of a script element
function(read_script path out)
  file(READ "${path}" text)
  string(TOLOWER "${text}" lower)
  foreach(forbidden "</script" "<!--")
    string(FIND "${lower}" "${forbidden}" position)
    if(NOT position EQUAL -1)
      message(FATAL_ERROR "${path} can't contain ${forbidden}")
    endif()
  endforeach()
  set(${out} "${text}" PARENT_SCOPE)
endfunction()

read_script("${ENGINE}" engine)
read_script("${ROOT}/web/worker.js" worker)
read_script("${ROOT}/web/page.js" page)

set(files "")
file(GLOB_RECURSE paths RELATIVE "${ROOT}"
  "${ROOT}/lib/*.jz" "${ROOT}/examples/*.jz")
# A browser can't load the library of a package
list(FILTER paths EXCLUDE REGEX "^examples/(dice\\.jz|packages/)")
foreach(path IN LISTS paths)
  read_script("${ROOT}/${path}" text)
  string(APPEND files
    "<script type=\"text/plain\" data-path=\"${path}\">\n${text}</script>\n")
endforeach()

file(READ "${ROOT}/web/index.html" html)
string(REPLACE "{{files}}" "${files}" html "${html}")
string(REPLACE "{{worker}}" "${worker}" html "${html}")
string(REPLACE "{{page}}" "${page}" html "${html}")
string(REPLACE "{{engine}}" "${engine}" html "${html}")
file(WRITE "${OUTPUT}" "${html}")
