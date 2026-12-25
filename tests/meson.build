test_config = executable('test_config', 'test_config.c',
  include_directories : src_inc,
  link_with : core_lib,
  dependencies : [math],
)
test('config', test_config)

test_snow = executable('test_snow', 'test_snow.c',
  include_directories : src_inc,
  link_with : core_lib,
  dependencies : [math],
)
test('snow', test_snow)

test_config_watch = executable('test_config_watch', 'test_config_watch.c',
  include_directories : src_inc,
  link_with : core_lib,
  dependencies : [math],
)
test('config_watch', test_config_watch)
