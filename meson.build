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

icon_installed = join_paths(get_option('prefix'), get_option('datadir'), 'icons/hicolor/scalable/apps/org.lunduke.LundukeVideo.svg')

executable(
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

install_data(
  'data/icons/hicolor/scalable/apps/org.lunduke.LundukeVideo.svg',
  install_dir: join_paths(get_option('datadir'), 'icons/hicolor/scalable/apps'),
)

install_man('data/lunduke-video.1')
