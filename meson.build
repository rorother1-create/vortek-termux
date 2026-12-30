project('vortek', 'c',
  version : '1.0',
  license : 'LGPL-2.1-or-later',
  meson_version : '>= 0.60.0',
  default_options : [
    'c_std=gnu11', 'buildtype=release', 'optimization=2', 'warning_level=1',
    # Termux (Android bionic) layout; override with --prefix for anything else.
    'prefix=/data/data/com.termux/files/usr', 'libdir=lib', 'bindir=bin', 'datadir=share', 'sysconfdir=etc',
  ])

# One folder, one build, Termux (Android bionic) only:
#   include/ + src/   shared code (arrays, ring_buffer, serializer, protocol) together with both halves:
#     client_*.c, vulkan_calls.c, vk_object_pool.c, descriptor_update_template.c  ->  libvulkan_vortek.so  (Vulkan ICD, runs in the app)
#     server_main.c, vk_context.c, request_handler.c, ...                         ->  vortek-server        (runs the calls on the GPU,
#                                                                                                          presents into Termux:X11)
#   termux/           launch scripts, tests, termux-packages recipe

cc = meson.get_compiler('c')

# The adrenotools hooks get a directory of their own: it is searched before everything else when Android's libraries are
# loaded for a custom driver, so in $PREFIX/lib Termux's libraries (libandroid-stub's libbinder_ndk.so, for one) would
# replace the system's.
hooks_dir = get_option('libdir') / 'vortek'

common_args = [
  '-Wno-unused-function',
  '-D_GNU_SOURCE',
  # The install prefix reaches the code through this one define (socket directory, texture cache, server location).
  '-DVORTEK_PREFIX="@0@"'.format(get_option('prefix')),
  # where the adrenotools hook libraries are installed
  '-DVORTEK_HOOKS_DIR="@0@"'.format(get_option('prefix') / hooks_dir),
]

thread_dep = dependency('threads')
dl_dep = cc.find_library('dl', required : false)
m_dep = cc.find_library('m', required : false)

# Vulkan headers come from include/vulkan (the version the serializer was generated against), and
# include/vulkan/vulkan_xlib.h / vulkan_xcb.h need no X11 headers, so the client builds without the
# vulkan-headers, libx11 or libxcb packages. These are plain -I paths, which the compiler always searches before
# the -isystem $PREFIX/include that termux-packages adds through c_args.
inc = include_directories('include')

shared_sources = files(
  'src/arrays.c',
  'src/ring_buffer.c',
)

client_sources = files(
  'src/client_main.c',
  'src/vulkan_calls.c',
  'src/client_vk_object.c',
  'src/vk_object_pool.c',
  'src/descriptor_update_template.c',
  'src/client_async_pipeline_manager.c',
)

server_sources = files(
  'src/server_main.c',
  'src/vk_context.c',
  'src/server_vk_object.c',
  'src/request_handler.c',
  'src/vulkan_helper.c',
  'src/resource_memory.c',
  'src/xwindow_swapchain.c',
  'src/x11_window.c',
  'src/ahb_present.c',
  'src/wsi_extensions.c',
  'src/texture_decoder.c',
  'src/shader_inspector.c',
  'src/server_async_pipeline_manager.c',
  'src/synchronization_object_manager.c',
  'src/termux_shm.c',
  'src/ahb_compat.c',
  'src/device_selection.c',
  'src/json_lite.c',
  'src/driver_package.c',
  'src/vulkan_loader.c',
  'src/bcn_support.c',
  'src/adrenotools_bridge.c',
)

# ---------------------------------------------------------------- client: libvulkan_vortek.so
vortek_lib = shared_library('vulkan_vortek',
  client_sources + shared_sources,
  include_directories : inc,
  c_args : common_args + ['-DVK_USE_PLATFORM_XLIB_KHR', '-DVK_USE_PLATFORM_XCB_KHR'],
  link_args : [
    '-Wl,-Bsymbolic',
    '-Wl,--version-script=' + meson.current_source_dir() / 'export_symbols',
  ],
  link_depends : files('export_symbols'),
  dependencies : [thread_dep, dl_dep, m_dep],
  install : true)

# ICD manifest pointing at the installed library (file name matches the original: vortek_icd.<arch>.json)
icd_conf = configuration_data()
icd_conf.set('VORTEK_ICD_LIBRARY_PATH',
             get_option('prefix') / get_option('libdir') / 'libvulkan_vortek.so')
# Default: <prefix>/share/vulkan/icd.d (= /data/data/com.termux/files/usr/share/vulkan/icd.d on Termux), a directory
# the Khronos loader searches on its own.
icd_dir = get_option('icd_dir')
if icd_dir == ''
  icd_dir = get_option('datadir') / 'vulkan' / 'icd.d'
endif
configure_file(
  input : 'vortek_icd.json.in',
  output : 'vortek_icd.' + host_machine.cpu_family() + '.json',
  configuration : icd_conf,
  install : true,
  install_dir : icd_dir)

# Test programs are only built by `meson test`, never as part of a normal / packaging build.
handshake_test = executable('handshake_test',
  files('termux/test/handshake_test.c', 'src/client_main.c') + shared_sources,
  include_directories : inc,
  c_args : common_args + ['-DVK_USE_PLATFORM_XLIB_KHR', '-DVK_USE_PLATFORM_XCB_KHR'],
  dependencies : [thread_dep, dl_dep],
  build_by_default : false)
test('handshake', handshake_test, timeout : 30)

# pure logic tests (no driver, no Android): device ranking, driver packages, driver loading / BCn policy
foreach t : [['device_selection', ['src/device_selection.c']],
             ['wsi_extensions', ['src/wsi_extensions.c']],
             ['driver_package', ['src/json_lite.c', 'src/driver_package.c']],
             ['driver_loader', ['src/json_lite.c', 'src/driver_package.c', 'src/vulkan_loader.c', 'src/bcn_support.c']]]
  test(t[0], executable(t[0] + '_test',
    files(['termux/test' / t[0] + '_test.c'] + t[1]),
    include_directories : inc,
    c_args : common_args,
    dependencies : [dl_dep],
    build_by_default : false), timeout : 30)
endforeach

# ---------------------------------------------------------------- server: vortek-server
build_server = get_option('build_renderer')

# ---------------------------------------------------------------- libadrenotools (custom drivers + BCeNabler), arm64 Android
adrenotools_opt = get_option('adrenotools')
have_adrenotools = false
if build_server and not adrenotools_opt.disabled()
  if host_machine.cpu_family() == 'aarch64' and add_languages('cpp', required : false, native : false) and cc.has_header('android/dlext.h')
    cxx = meson.get_compiler('cpp')
    log_dep = cxx.find_library('log', required : false)
    android_dep = cxx.find_library('android', required : false)
    have_adrenotools = log_dep.found()
  endif
  if not have_adrenotools and adrenotools_opt.enabled()
    error('-Dadrenotools=enabled needs an aarch64 Android toolchain with a C++ compiler and liblog')
  endif
endif

adrenotools_args = []
adrenotools_link = []
adrenotools_incs = []
if have_adrenotools
  # vendored (one change, see VENDORED.md): third_party/libadrenotools (BSD-2-Clause). Built without warnings, it is not our code.
  at = 'third_party/libadrenotools'
  at_options = ['cpp_std=c++17', 'warning_level=0']
  at_public_inc = include_directories(at / 'include')
  at_private_inc = include_directories(at, at / 'include', at / 'lib/linkernsbypass')
  linkernsbypass = static_library('linkernsbypass',
    files(at / 'lib/linkernsbypass/android_linker_ns.cpp', at / 'lib/linkernsbypass/elf_soname_patcher.cpp'),
    include_directories : at_private_inc,
    dependencies : [android_dep, dl_dep],
    override_options : at_options,
    pic : true)
  adrenotools = static_library('adrenotools',
    files(at / 'src/driver.cpp', at / 'src/bcenabler.cpp'),
    include_directories : at_private_inc,
    dependencies : [android_dep],
    override_options : at_options)
  # the hook libraries adrenotools loads at run time, installed into hooks_dir
  hook_impl = shared_library('hook_impl',
    files(at / 'src/hook/hook_impl.cpp'),
    include_directories : at_private_inc,
    link_with : linkernsbypass,
    dependencies : [log_dep, android_dep, dl_dep],
    gnu_symbol_visibility : 'hidden',
    override_options : at_options,
    install : true,
    install_dir : hooks_dir)
  foreach hook : ['main_hook', 'file_redirect_hook', 'gsl_alloc_hook']
    shared_library(hook,
      files(at / 'src/hook' / hook + '.c'),
      include_directories : at_private_inc,
      link_with : hook_impl,
      link_args : ['-Wl,-z,global'],
      gnu_symbol_visibility : 'hidden',
      override_options : ['warning_level=0'],
      install : true,
      install_dir : hooks_dir)
  endforeach
  # the hooks are C++; their runtime is the one library from $PREFIX/lib they need
  # (a script, not install_symlink(), which fails when the target is not in the staging directory)
  meson.add_install_script('sh', '-c', 'ln -sf ../libc++_shared.so "$MESON_INSTALL_DESTDIR_PREFIX/$1/libc++_shared.so"',
                           'sh', hooks_dir)
  if get_option('android_stubs')
    subdir('third_party/mesa_android_stub')
  endif
  adrenotools_args = ['-DVORTEK_HAVE_ADRENOTOOLS']
  adrenotools_incs = [at_public_inc]
  adrenotools_link = [adrenotools, linkernsbypass]
endif

if build_server
  # Only src/x11_window.c uses these: Xlib, and xcb's DRI3 + Present for zero-copy presentation
  x11_deps = [dependency('x11'), dependency('x11-xcb'), dependency('xcb-dri3'), dependency('xcb-present')]

  vortek_server = executable('vortek-server',
    server_sources + shared_sources,
    include_directories : [inc] + adrenotools_incs,
    c_args : common_args + ['-DVORTEK_SERVER_BUILD', '-DVK_USE_PLATFORM_ANDROID_KHR'] + adrenotools_args,
    link_with : adrenotools_link,
    dependencies : x11_deps + [thread_dep, dl_dep, m_dep] + (have_adrenotools ? [android_dep, log_dep] : []),
    install : true)

  # driver packages (meta.json + libvulkan_*.so) can be dropped here and selected with --driver NAME
  install_emptydir(get_option('datadir') / 'vortek' / 'drivers')
  # the one user command: settings, custom drivers, launching apps (vortek-conf -h)
  install_data('termux/vortek-conf.sh', rename : 'vortek-conf', install_dir : get_option('bindir'), install_mode : 'rwxr-xr-x')
  # login shells stop offering software Vulkan drivers (lavapipe, SwiftShader) to apps
  install_data('termux/vortek-profile.sh', rename : 'vortek-vulkan.sh', install_dir : get_option('sysconfdir') / 'profile.d')

  # environment helper used by `vortek-conf --run` (share/vortek/vortek-env.sh)
  install_data('termux/vortek-env.sh', install_dir : get_option('datadir') / 'vortek')

  # Client + server end to end, with a fake libvulkan (no GPU, no X server needed)
  test('e2e', find_program('bash'),
    args : [files('termux/test/e2e.sh'), meson.project_build_root()],
    depends : [vortek_lib, vortek_server],
    timeout : 60)
endif

summary({
  'Prefix' : get_option('prefix'),
  'Client (libvulkan_vortek.so)' : true,
  'Server (vortek-server)' : build_server,
  'Custom drivers + BCeNabler (adrenotools)' : have_adrenotools,
}, section : 'Vortek')
