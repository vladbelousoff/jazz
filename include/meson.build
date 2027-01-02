configure_file(
  output: 'jz_version.h',
  configuration: {'JZ_VERSION': '"@0@"'.format(meson.project_version())},
  install: not meson.is_subproject(),
  install_dir: home / 'include')
if meson.is_subproject()
  subdir_done()
endif

foreach file : ['jz.h', 'jz.hpp']
  copies += fs.copyfile(file, install: true, install_dir: home / 'include')
endforeach
