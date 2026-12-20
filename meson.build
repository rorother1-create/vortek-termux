project('vortek', 'c',
  version : '1.0',
  license : 'LGPL-2.1-or-later',
  meson_version : '>= 0.59.0',
  default_options : [
    'c_std=gnu11', 'buildtype=release', 'optimization=2', 'warning_level=1',
    # Termux (Android bionic) layout; override with --prefix for anything else.
    'prefix=/data/data/com.termux/files/usr', 'libdir=lib', 'bindir=bin', 'datadir=share',
  ])

# One folder, one build, Termux (Android bionic) only:
#   include/ + src/   shared code (arrays, ring_buffer, serializer, protocol) together with both halves:
#     client_*.c, vulkan_calls.c, vk_object_pool.c, descriptor_update_template.c  ->  libvulkan_vortek.so  (Vulkan ICD, runs in the app)
#     server_main.c, vk_context.c, request_handler.c, ...                         ->  vortek-server        (runs the calls on the GPU,
#                                                                                                          presents into Termux:X11)
#   termux/           launch scripts, tests, termux-packages recipe

cc = meson.get_compiler('c')

common_args = [
  '-Wno-unused-function',
  '-Wno-discarded-qualifiers',
  '-D_GNU_SOURCE',
  # The install prefix reaches the code through this one define (socket directory, texture cache, server location).
  '-DVORTEK_PREFIX="@0@"'.format(get_option('prefix')),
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
  'src/texture_decoder.c',
  'src/shader_inspector.c',
  'src/server_async_pipeline_manager.c',
  'src/synchronization_object_manager.c',
  'src/termux_shm.c',
  'src/ahb_compat.c',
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

# ---------------------------------------------------------------- server: vortek-server
build_server = get_option('build_renderer')

if build_server
  x11_dep = dependency('x11')   # Xlib: only src/x11_window.c uses it

  vortek_server = executable('vortek-server',
    server_sources + shared_sources,
    include_directories : inc,
    c_args : common_args + ['-DVORTEK_SERVER_BUILD', '-DVK_USE_PLATFORM_ANDROID_KHR'],
    dependencies : [x11_dep, thread_dep, dl_dep, m_dep],
    install : true)

  # Launcher + environment helper (installed as `vortek-x11` and share/vortek/vortek-env.sh)
  install_data('termux/vortek-env.sh', install_dir : get_option('datadir') / 'vortek')
  install_data('termux/start-x11.sh',
               rename : 'vortek-x11',
               install_dir : get_option('bindir'),
               install_mode : 'rwxr-xr-x')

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
}, section : 'Vortek')
