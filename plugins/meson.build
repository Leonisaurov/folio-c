plugin_inc = include_directories('../include')

foreach example : ['counter', 'progress', 'clock']
  shared_module(example, 'examples/@0@/@0@.c'.format(example),
    include_directories: plugin_inc,
    dependencies: [cairo_dep, json_dep],
    name_prefix: '',
    install: false,
  )
  configure_file(
    input: 'examples/@0@/manifest.toml'.format(example),
    output: '@0@-manifest.toml'.format(example),
    copy: true,
  )
endforeach

configure_file(
  input: 'examples/lua-hello/manifest.toml',
  output: 'lua-hello-manifest.toml',
  copy: true,
)
configure_file(
  input: 'examples/lua-hello/plugin.lua',
  output: 'lua-hello-plugin.lua',
  copy: true,
)
