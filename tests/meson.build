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

test_season = executable('test_season', 'test_season.c',
  include_directories : src_inc,
  link_with : core_lib,
  dependencies : [math, threads],
)
test('season', test_season)
