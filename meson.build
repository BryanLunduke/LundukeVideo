project(
  'lunduke-video',
  'cpp',
  version: '1.1.0',
  license: 'GPL-3.0-or-later',
  meson_version: '>=0.56.0',
  default_options: [
    'cpp_std=c++17',
    'warning_level=2',
    'werror=false',
  ],
)

# X11 only. LCOS runs the XFCE desktop on the XLibre X server.
gtkmm_dep = dependency('gtkmm-3.0', version: '>=3.24')
mpv_dep = dependency('mpv')
epoxy_dep = dependency('epoxy')
gdk_x11_dep = dependency('gdk-x11-3.0')
x11_dep = dependency('x11')

icon_installed = join_paths(get_option('prefix'), get_option('datadir'), 'icons/hicolor/128x128/apps/org.lunduke.LundukeVideo.png')
shader_dir = join_paths(get_option('prefix'), get_option('datadir'), 'lunduke-video/shaders')

lunduke_video = executable(
  'lunduke-video',
  files(
    'src/main.cpp',
    'src/application.cpp',
    'src/main_window.cpp',
    'src/video_area.cpp',
    'src/player.cpp',
  ),
  dependencies: [gtkmm_dep, mpv_dep, epoxy_dep, gdk_x11_dep, x11_dep],
  cpp_args: [
    '-DLUNDUKE_VIDEO_VERSION="@0@"'.format(meson.project_version()),
    '-DLUNDUKE_VIDEO_ICON_INSTALLED="@0@"'.format(icon_installed),
    '-DLUNDUKE_VIDEO_SHADER_DIR="@0@"'.format(shader_dir),
  ],
  install: true,
)

test_time = executable(
  'test_time_format',
  files('tests/test_time_format.cpp'),
  install: false,
)
test('time_format', test_time)

gdk_dep = dependency('gdk-3.0')
test_policy = executable(
  'test_playback_policy',
  files('tests/test_playback_policy.cpp'),
  dependencies: [mpv_dep, gdk_dep],
  install: false,
)
test('playback_policy', test_policy)

test_launch = executable(
  'test_launch',
  files('tests/test_launch.cpp'),
  install: false,
)
test('launch', test_launch)

test_load = executable(
  'test_loadfile',
  files('tests/test_loadfile.cpp'),
  dependencies: [mpv_dep],
  install: false,
)
test('loadfile', test_load)

glibmm_dep = dependency('glibmm-2.4')
giomm_dep = dependency('giomm-2.4')
glib_dep = dependency('glib-2.0')

test_media = executable(
  'test_media_open',
  files('tests/test_media_open.cpp'),
  dependencies: [glibmm_dep, giomm_dep],
  install: false,
)
test('media_open', test_media, is_parallel: false)

test_mpv = executable(
  'test_mpv_behavior',
  files('tests/test_mpv_behavior.cpp'),
  dependencies: [mpv_dep],
  install: false,
)
test('mpv_behavior', test_mpv, timeout: 60)

test_player = executable(
  'test_player_session',
  files('tests/test_player_session.cpp', 'src/player.cpp'),
  dependencies: [glibmm_dep, mpv_dep, epoxy_dep, x11_dep],
  install: false,
)
test('player_session', test_player, timeout: 60)

test_cli = executable(
  'test_cli',
  files('tests/test_cli.cpp'),
  dependencies: [glib_dep],
  install: false,
)
test('cli', test_cli, args: [lunduke_video.full_path()], timeout: 60, is_parallel: false)

test_effect = executable(
  'test_video_effect',
  files('tests/test_video_effect.cpp'),
  cpp_args: '-DLUNDUKE_SHADER_SRC="@0@"'.format(join_paths(meson.current_source_dir(), 'data/shaders')),
  install: false,
)
test('video_effect', test_effect)

test_menu = executable(
  'test_menu_mnemonics',
  files('tests/test_menu_mnemonics.cpp'),
  install: false,
)
test('menu_mnemonics', test_menu)

test_shader = executable(
  'test_shader_load',
  files('tests/test_shader_load.cpp'),
  dependencies: [mpv_dep, epoxy_dep, x11_dep],
  install: false,
)
test(
  'shader_load',
  test_shader,
  args: [join_paths(meson.current_source_dir(), 'data/shaders')],
  timeout: 120,
  is_parallel: false,
)

test(
  'no_qt',
  find_program('tests/no_qt.sh'),
  args: [join_paths(meson.current_build_dir(), 'lunduke-video')],
)

install_data(
  'data/org.lunduke.LundukeVideo.desktop',
  install_dir: join_paths(get_option('datadir'), 'applications'),
)

install_data(
  'data/org.lunduke.LundukeVideo.metainfo.xml',
  install_dir: join_paths(get_option('datadir'), 'metainfo'),
)

# App icon: hicolor PNGs are authoritative (same as Lunduke Video Editor and Lunduke
# Paint). No scalable SVG: GTK prefers SVG over PNG and would ignore the
# hand-tuned 16/24/32 px drawings. Sources live in data/icons/source/.
app_icon_sizes = ['16', '24', '32', '48', '64', '128', '256']
foreach size : app_icon_sizes
  install_data(
    'data/icons/hicolor/' + size + 'x' + size + '/apps/org.lunduke.LundukeVideo.png',
    install_dir: join_paths(get_option('datadir'), 'icons/hicolor/' + size + 'x' + size + '/apps'),
  )
endforeach

install_man('data/lunduke-video.1')

install_data(
  [
    'data/shaders/crt-bw.glsl',
    'data/shaders/crt-color.glsl',
    'data/shaders/crt-vhs.glsl',
  ],
  install_dir: join_paths(get_option('datadir'), 'lunduke-video/shaders'),
)
