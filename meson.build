project('mango', ['c'],
  version : '0.15.6',
)

subdir('protocols')

is_nixos = false
os_release = run_command('cat', '/etc/os-release', check: false)
if os_release.returncode() == 0
    if os_release.stdout().contains('ID=nixos')
        is_nixos = true
    endif
endif

prefix = get_option('prefix')
sysconfdir = get_option('sysconfdir')

# 如果 sysconfdir 以 prefix 开头，去掉 prefix
if sysconfdir.startswith(prefix) and not is_nixos
  sysconfdir = sysconfdir.substring(prefix.length())
  # 确保 sysconfdir 是绝对路径
  if not sysconfdir.startswith('/')
    sysconfdir = '/' + sysconfdir
  endif
endif

cc = meson.get_compiler('c')
libm = cc.find_library('m')
libdrm = dependency('libdrm')
xcb = dependency('xcb', required : get_option('xwayland'))
xlibs = dependency('xcb-icccm', required : get_option('xwayland'))
wayland_server_dep = dependency('wayland-server',version: '>=1.23.1')
wlroots_dep = dependency('wlroots-0.20',version: '>=0.20.0')
xkbcommon_dep = dependency('xkbcommon')
libinput_dep = dependency('libinput',version: '>=1.27.1')
libwayland_client_dep = dependency('wayland-client')
pcre2_dep = dependency('libpcre2-8')
libscenefx_dep = dependency('scenefx-0.5',version: '>=0.5.0')
pixman_dep = dependency('pixman-1')
cjson_dep = dependency('libcjson')
pangocairo_dep = dependency('pangocairo')

# Lua scripting — prefer LuaJIT, fall back to Lua 5.4
lua_plugin_opt = get_option('lua_plugin')
luajit_dep = dependency('luajit', version : '>=2.1', required : false)
if lua_plugin_opt.disabled()
  lua_dep = []
  lua_found = false
  message('Lua plugin disabled (-Dlua_plugin=disabled)')
elif luajit_dep.found()
  lua_dep = luajit_dep
  lua_found = true
  message('Using LuaJIT for Lua plugin')
else
  lua54_dep = dependency('lua-5.4', required : false)
  if lua54_dep.found()
    lua_dep = lua54_dep
    lua_found = true
    message('Using Lua 5.4 for Lua plugin')
  else
    if lua_plugin_opt.enabled()
      error('lua_plugin=enabled but neither luajit nor lua-5.4 was found')
    endif
    lua_dep = []
    lua_found = false
    message('Lua not found — Lua plugin disabled')
  endif
endif

# version info
git = find_program('git', required : false)
is_git_repo = false

# check if current directory is a git repo
if git.found()
  git_status = run_command(git, 'rev-parse', '--is-inside-work-tree', check : false)
  if git_status.returncode() == 0 and git_status.stdout().strip() == 'true'
    is_git_repo = true
  endif
endif

if is_git_repo
  # if current directory is a git repo, get commit hash and latest tag
  commit_hash = run_command(git, 'rev-parse', '--short', 'HEAD', check : false).stdout().strip()
  latest_tag = meson.project_version()
  version_with_hash = '@0@(@1@)'.format(latest_tag, commit_hash)
else
  # if not a git repo, use project version and "release" string
  commit_hash = 'release'
  latest_tag = meson.project_version()
  version_with_hash = '@0@(@1@)'.format(latest_tag, commit_hash)
endif

# define compilation args
c_args = [
  '-g',
  '-Wno-unused-function',
  '-DWLR_USE_UNSTABLE',
  '-D_POSIX_C_SOURCE=200809L',
  '-DVERSION="@0@"'.format(version_with_hash),
  '-DSYSCONFDIR="@0@"'.format('/etc'),
]

# add debug args only when debug option is enabled
if get_option('asan')
  c_args += [
    '-fsanitize=address',
    '-fno-omit-frame-pointer',
    '-fno-optimize-sibling-calls'
  ]
endif

if xcb.found() and xlibs.found()
  c_args += '-DXWAYLAND'
endif

# define link args
link_args = []
if get_option('asan')
  link_args += '-fsanitize=address'
endif

mango_deps = [
  libm,
  libdrm,
  xcb,
  xlibs,
  libscenefx_dep,
  wayland_server_dep,
  wlroots_dep,
  xkbcommon_dep,
  libinput_dep,
  libwayland_client_dep,
  pcre2_dep,
  pixman_dep,
  cjson_dep,
  pangocairo_dep,
]

mango_c_args = c_args

if lua_found
  mango_deps += lua_dep
  mango_c_args += '-DLUA_PLUGIN'
  mango_c_args += '-DMANGODATADIR="@0@"'.format(join_paths(prefix, 'share/mango'))
endif

executable('mango',
  'src/mango.c',
  'src/common/util.c',
  'src/common/json_mini.c',
  'src/draw/cairo-node.c',
  'src/draw/canvas.c',
  'src/draw/text-node.c',

  wayland_sources,
  dependencies : mango_deps,
  install : true,
  c_args : mango_c_args,
  link_args : link_args,
)

# build mmsg

wayland_scanner_client_header = generator(
  wayland_scanner,
  output: '@BASENAME@-protocol.h', 
  arguments: ['client-header', '@INPUT@', '@OUTPUT@']
)

wayland_scanner_private_code = generator(
  wayland_scanner,
  output: '@BASENAME@-protocol.c',
  arguments: ['private-code', '@INPUT@', '@OUTPUT@']
)

# use generator in mmsg target
executable('mmsg',
  'mmsg/mmsg.c',
  dependencies: [
    libwayland_client_dep
  ],
  install: true,
  c_args: [
    '-g',
    '-Wno-unused-function',
  ],
)

mandir = get_option('mandir')
desktop_install_dir = join_paths(prefix, 'share/wayland-sessions')
portal_install_dir = join_paths(prefix, 'share/xdg-desktop-portal')
install_data('assets/mango.desktop', install_dir : desktop_install_dir)
install_data('assets/mango-portals.conf', install_dir : portal_install_dir)
install_data('assets/config.conf', install_dir : join_paths(sysconfdir, 'mango'))
install_data('mmsg/mmsg.1', install_dir : join_paths(mandir, 'man1'))

# Lua plugin assets — installed only when present in the source tree
# (added by later phases of the Lua rebase)
fs = import('fs')
lua_install_dir = join_paths(prefix, 'share/mango/lua')
if fs.exists('assets/init.lua.default')
  install_data('assets/init.lua.default', install_dir : lua_install_dir)
endif
if fs.exists('assets/util/spawn_target.lua')
  install_data('assets/util/spawn_target.lua', install_dir : join_paths(lua_install_dir, 'util'))
endif
if fs.exists('assets/util/rules.lua')
  install_data('assets/util/rules.lua', install_dir : join_paths(lua_install_dir, 'util'))
endif
if fs.exists('assets/plugins/per_tag_mode.lua')
  install_data('assets/plugins/per_tag_mode.lua', install_dir : join_paths(lua_install_dir, 'plugins'))
endif
if fs.exists('assets/plugins/session.lua')
  install_data('assets/plugins/session.lua', install_dir : join_paths(lua_install_dir, 'plugins'))
endif
if fs.exists('assets/autostart.sh.example')
  install_data('assets/autostart.sh.example', install_dir : join_paths(prefix, 'share/mango/examples'))
endif

# The decoration Lua modules (T080), laid out to mirror assets/ so the module
# names are the same installed as they are in the source tree:
#
#   <prefix>/share/mango/lua/deco/{init,shape,color}.lua
#   <prefix>/share/mango/lua/vendor/awesome/{shape,matrix}.lua
#
# lua_plugin.h already puts MANGODATADIR/lua/?.lua and .../?/init.lua on
# package.path, so require("deco") and require("deco.shape") resolve with no
# new search-path entry. assets/deco/init.lua then derives the vendor path
# from its own file location.
#
# NOTHING may put the deco directory itself on package.path. The vendored
# module is required under the bare name `shape`, so a search path pointing
# straight at it resolves that name to deco/shape.lua, which requires deco,
# which requires shape. Found by L3-SHAPE before it could be shipped.
deco_lua_dir = join_paths(lua_install_dir, 'deco')
foreach f : ['init.lua', 'shape.lua', 'color.lua']
  if fs.exists(join_paths('assets/deco', f))
    install_data(join_paths('assets/deco', f), install_dir : deco_lua_dir)
  endif
endforeach

# Vendored from AwesomeWM, GPL-2.0-or-later. The licence travels with the
# files rather than sitting only at the top of the source tree, because these
# two are what a packaged install actually ships.
vendor_lua_dir = join_paths(lua_install_dir, 'vendor', 'awesome')
foreach f : ['shape.lua', 'matrix.lua']
  if fs.exists(join_paths('assets/vendor/awesome', f))
    install_data(join_paths('assets/vendor/awesome', f),
                 install_dir : vendor_lua_dir)
  endif
endforeach
if fs.exists('LICENSE.awesome')
  install_data('LICENSE.awesome', install_dir : vendor_lua_dir)
endif
