# Mesa's stand-ins for Android platform libraries (see VENDORED.md). Kept in their own build directory so that nothing
# links against them by accident.
stub_inc = include_directories('include')

foreach lib : ['hardware', 'log', 'nativewindow', 'sync']
  shared_library(lib,
    files('src' / lib + '_stub.cpp'),
    include_directories : stub_inc,
    override_options : ['cpp_std=c++17', 'warning_level=0'],
    install : true,
    install_dir : hooks_dir)
endforeach
