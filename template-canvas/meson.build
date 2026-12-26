# A FreeBSD-X app that draws for itself, built against the installed SDK (the
# freebsd-x package):
#   meson setup build && ninja -C build && ./bundle.sh
project('board', 'cpp',
  version         : '0.1.0',
  default_options : ['cpp_std=c++23', 'warning_level=3'])

# (include_type: the SDK's headers count as system headers, so its warnings
# don't show among the app's own.)
executable('board', 'src/main.cc',
  dependencies : dependency('fbx-ui', include_type : 'system'))
