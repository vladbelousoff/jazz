project('yyjson', 'c', version: '0.13.0')

include = include_directories('src')
yyjson_dep = declare_dependency(
  include_directories: include,
  link_with: static_library('yyjson', 'src/yyjson.c',
    include_directories: include,
    pic: true))
