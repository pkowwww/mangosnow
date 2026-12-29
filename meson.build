project('mangosnow', 'c',
  version : '0.8.4',
  license : 'MIT',
  default_options : [
    'c_std=c11',
    'warning_level=3',
    'werror=true',
    'buildtype=release',
    'b_lto=true',
  ],
)

cc = meson.get_compiler('c')
add_project_arguments(cc.get_supported_arguments([
  '-Wshadow',
  '-Wconversion',
  '-Wstrict-prototypes',
  '-Wmissing-prototypes',
  '-Wno-unused-parameter',
]), language : 'c')
add_project_arguments('-D_GNU_SOURCE', language : 'c')
add_project_arguments('-DVERSION="@0@"'.format(meson.project_version()), language : 'c')

wayland_client = dependency('wayland-client')
wayland_protocols = dependency('wayland-protocols')
cjson = dependency('libcjson')
math = cc.find_library('m', required : true)
threads = dependency('threads')
gbm = dependency('gbm')
libdrm = dependency('libdrm')

scanner = find_program('wayland-scanner')
proto_dir = wayland_protocols.get_variable(pkgconfig : 'pkgdatadir')

gen_header = generator(scanner,
  output : '@BASENAME@-protocol.h',
  arguments : ['client-header', '@INPUT@', '@OUTPUT@'],
)
gen_code = generator(scanner,
  output : '@BASENAME@-protocol.c',
  arguments : ['private-code', '@INPUT@', '@OUTPUT@'],
)

wlr_layer_xml = files('protocols/wlr-layer-shell-unstable-v1.xml')
fractional_xml = files(proto_dir / 'staging/fractional-scale/fractional-scale-v1.xml')
viewporter_xml = files(proto_dir / 'stable/viewporter/viewporter.xml')
xdg_shell_xml = files(proto_dir / 'stable/xdg-shell/xdg-shell.xml')
linux_dmabuf_xml = files(proto_dir / 'unstable/linux-dmabuf/linux-dmabuf-unstable-v1.xml')

protocol_sources = [
  gen_header.process(xdg_shell_xml),
  gen_code.process(xdg_shell_xml),
  gen_header.process(wlr_layer_xml),
  gen_code.process(wlr_layer_xml),
  gen_header.process(fractional_xml),
  gen_code.process(fractional_xml),
  gen_header.process(viewporter_xml),
  gen_code.process(viewporter_xml),
  gen_header.process(linux_dmabuf_xml),
  gen_code.process(linux_dmabuf_xml),
]

src_inc = include_directories('src')

core_sources = [
  'src/config.c',
  'src/config_options.c',
  'src/config_watch.c',
  'src/bar_config.c',
  'src/config_toml.c',
  'src/snow.c',
  'src/snow_flake.c',
  'src/snow_fx.c',
  'src/snow_piles.c',
  'src/snow_pile_physics.c',
  'src/snow_balls.c',
  'src/thread_pool.c',
]

core_lib = static_library('mangosnow_core', core_sources,
  include_directories : src_inc,
  dependencies : [math, threads],
)

sources = [
  'src/main.c',
  'src/ipc.c',
  'src/input.c',
  'src/sprites.c',
  'src/render.c',
  'src/render_pixbuf.c',
  'src/render_piles.c',
  'src/render_balls.c',
  'src/render_flakes.c',
  'src/render_fx.c',
  'src/render_scene.c',
  'src/render_damage.c',
  'src/wayland.c',
  'src/wayland_buffer.c',
  'src/wayland_output.c',
  'src/wayland_clients.c',
  'src/wayland_pointer.c',
  'src/wayland_loop.c',
  'src/wayland_timeout.c',
  'src/wayland_registry.c',
] + protocol_sources

mangosnow = executable('mangosnow', sources,
  include_directories : src_inc,
  link_with : core_lib,
  dependencies : [wayland_client, cjson, math, threads, gbm, libdrm],
  install : true,
)

subdir('tests')
