test_config = executable('test_config', 'test_config.c',
  include_directories : src_inc,
  link_with : core_lib,
  dependencies : [math, threads],
)
test('config', test_config)

test_snow = executable('test_snow', 'test_snow.c',
  include_directories : src_inc,
  link_with : core_lib,
  dependencies : [math, threads],
)
test('snow', test_snow)

test_config_watch = executable('test_config_watch', 'test_config_watch.c',
  include_directories : src_inc,
  link_with : core_lib,
  dependencies : [math, threads],
)
test('config_watch', test_config_watch)

test_thread_pool = executable('test_thread_pool', 'test_thread_pool.c',
  include_directories : src_inc,
  link_with : core_lib,
  dependencies : [math, threads],
)
test('thread_pool', test_thread_pool)

test_wayland_loop = executable('test_wayland_loop',
  ['test_wayland_loop.c', '../src/wayland_timeout.c'],
  include_directories : src_inc,
  dependencies : [wayland_client],
)
test('wayland_loop', test_wayland_loop)

test_input = executable('test_input',
  ['test_input.c', '../src/input.c'],
  include_directories : src_inc,
  link_args : ['-Wl,--wrap=ioctl'],
)
test('input', test_input)

test('check_config_valid', mangosnow,
  args : ['--check-config', '--config', meson.current_source_dir() / 'config-valid.toml'],
)
test('check_config_invalid', mangosnow,
  args : ['--check-config', '--config', meson.current_source_dir() / 'config-invalid.toml'],
  should_fail : true,
)
test('check_config_invalid_override', mangosnow,
  args : ['--check-config', '--config', meson.current_source_dir() / 'config-valid.toml',
          '--set', 'count=not-a-number'],
  should_fail : true,
)
