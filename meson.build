# ── sdk/xkit — UI toolkit subcomponent ───────────────────────────────────────
# Included via subdir('sdk/xkit') from the root meson.build.
# Expects the following variables to exist in the parent scope (set in root):
#   xrender_dep, libx2d (sdk/x2d), thread_dep, gbm_dep, egl_dep, glesv2_dep, ffmpeg_deps, gtest_dep
# Exports:
#   libxkit   — static_library target
#   xkit_dep  — declare_dependency wrapping libxkit + xrender_dep

xkit_srcs = files(
  'src/engine.cc',
  'src/widget.cc',
  'src/component.cc',
  'src/widget_popups.cc',
  'src/widget_table.cc',
  'src/widget_controls.cc',
  'src/widget_text.cc',
  'src/widget_multiline.cc',
  'src/widget_scroll.cc',
  'src/widget_display.cc',
  'src/widget_gestures.cc',
  'src/list_view.cc',
  'src/canvas.cc',
  'src/application.cc',
  'src/xbus_client.cc',
  'src/fetch.cc',
  'src/web_data.cc',
  'src/clipboard.cc',
  'src/app_settings.cc',
  'src/kept_aside.cc',
  'src/print.cc',
  'src/print_pdf.cc',
  'src/translator.cc',
  'src/local_time.cc',
  'src/a11y_phrasing.cc',
  'src/dialog.cc',
  'src/menu.cc',
  'src/toast.cc',
  'src/audio_player.cc',
  'src/audio_stream.cc',
  'src/gpu_surface.cc',
  'src/video_surface.cc',
  'src/video_decoder.cc',
  'src/media_file.cc',
  'src/media_licence.cc',
  # ipc_socket and xbus_message_pool are xserver primitives required by xbus_client
  '../../core/xserver/src/ipc_socket.cc',
  '../../core/xserver/src/xbus_message_pool.cc',
  # crash handler: application.cc installs it, so it lives in libxkit
  '../../core/xserver/src/crash_handler.cc',
)

execinfo_dep = meson.get_compiler('cpp').find_library('execinfo')  # backtrace() for crash_handler

# Include dirs (paths relative to sdk/xkit/)
xkit_inc = include_directories(
  'include',
  '../../include',
  '../../sdk/xrender/include',
  '../../sdk/x2d/include',
  '../../core/xserver/include',
  '/usr/local/include/libdrm',
)

libxkit = static_library('xkit',
  xkit_srcs,
  include_directories : xkit_inc,
  # Do not link_with libxrender here; libfbx-ui handles the final link
  # so we avoid pulling xrender objects into both libxkit and libxrender.
  # freetype_dep is needed because xrender headers (font_manager.h) are
  # transitively included by xkit headers via render_node.h → display_list.h.
  dependencies        : [xraster_dep, thread_dep, gbm_dep, egl_dep, glesv2_dep, freetype_dep, harfbuzz_dep, execinfo_dep, dependency('zlib')] + ffmpeg_deps,
)

xkit_dep = declare_dependency(
  # (the 2D canvas, sdk/x2d, with it: CanvasWidget draws by it)
  link_with           : [libxkit, libx2d, libx2d_gpu],
  include_directories : xkit_inc,
  # xrender_dep propagates transitively to every consumer of xkit_dep;
  # execinfo_dep so consumers link backtrace() pulled in by crash_handler.
  # (libcrypto: media_licence.cc)
  dependencies        : [xrender_dep, xraster_dep, thread_dep, gbm_dep, egl_dep, glesv2_dep, execinfo_dep, dependency('zlib'),
                         meson.get_compiler('cpp').find_library('crypto')] + ffmpeg_deps,
)

# ── Unit tests ────────────────────────────────────────────────────────────────
if gtest_dep.found()
  foreach t : [
    ['xkit_scroll_view',   'tests/unit/scroll_view_test.cc',   'xkit ScrollView'],
    ['xkit_touch_router',  'tests/unit/touch_router_test.cc',  'xkit TouchRouter'],
    ['xkit_adaptive',      'tests/unit/adaptive_test.cc',      'xkit Adaptive'],
    ['xkit_touch_target',  'tests/unit/touch_target_test.cc',  'xkit TouchTarget'],
    ['xkit_text_input',    'tests/unit/text_input_test.cc',    'xkit TextInput'],
    ['xkit_image',         'tests/unit/image_test.cc',         'xkit ImageWidget'],
    ['xkit_layout',        'tests/unit/layout_test.cc',        'xkit Layout'],
    ['xkit_animation',     'tests/unit/animation_test.cc',     'xkit Animation'],
    ['xkit_post_at_exit',  'tests/unit/post_at_exit_test.cc',  'xkit PostAtExit'],
    ['xkit_hit_test',      'tests/unit/hit_test.cc',           'xkit HitTest'],
    ['xkit_component',     'tests/unit/component_test.cc',     'xkit Component'],
    ['xkit_ui',            'tests/unit/ui_test.cc',            'xkit Ui'],
    ['xkit_tab_bar',       'tests/unit/tab_bar_test.cc',       'xkit Tab Bar'],
    ['xkit_three_tree',    'tests/unit/three_tree_test.cc',    'xkit ThreeTree'],
    ['xkit_event',         'tests/unit/event_test.cc',         'xkit Event'],
    ['xkit_cursor',        'tests/unit/cursor_test.cc',        'xkit Cursor'],
    ['xkit_tab_model',     'tests/unit/tab_model_test.cc',     'xkit TabModel'],
    ['xkit_title_bar',     'tests/unit/title_bar_test.cc',     'xkit TitleBar'],
    ['xkit_overlay',       'tests/unit/overlay_test.cc',       'xkit Overlay'],
    ['xkit_widget_render', 'tests/unit/widget_render_test.cc',  'xkit WidgetRender'],
    ['xkit_multiline',     'tests/unit/multiline_input_test.cc','xkit MultilineInput'],
    ['xkit_text_edit',     'tests/unit/text_edit_test.cc',      'xkit TextEdit'],
    ['xkit_syntax',        'tests/unit/syntax_test.cc',         'xkit Syntax'],
    ['xkit_cursor_input',  'tests/unit/cursor_input_test.cc',   'xkit CursorInput'],
    ['xkit_drag_source',   'tests/unit/drag_source_test.cc',    'xkit DragSource'],
    ['xkit_list_view',     'tests/unit/list_view_test.cc',      'xkit ListView'],
    ['xkit_dropdown',      'tests/unit/dropdown_test.cc',      'xkit Dropdown'],
    ['xkit_dialog',        'tests/unit/dialog_test.cc',        'xkit Dialog'],
    ['xkit_menu',          'tests/unit/menu_test.cc',          'xkit Menu'],
    ['xkit_pointer_button','tests/unit/pointer_button_test.cc', 'xkit PointerButton'],
    ['xkit_segmented',     'tests/unit/segmented_control_test.cc','xkit SegmentedControl'],
    ['xkit_table',         'tests/unit/table_test.cc',         'xkit Table'],
    ['xkit_toast',         'tests/unit/toast_test.cc',         'xkit Toast'],
    ['xkit_expander',      'tests/unit/expander_test.cc',      'xkit Expander'],
    ['xkit_stepper',       'tests/unit/stepper_test.cc',       'xkit Stepper'],
    ['xkit_calendar',      'tests/unit/calendar_test.cc',      'xkit Calendar'],
    ['xkit_date_picker',   'tests/unit/date_picker_test.cc',   'xkit DatePicker'],
    ['xkit_spinner',       'tests/unit/spinner_test.cc',       'xkit Spinner'],
    ['xkit_lent_buffers',  'tests/unit/lent_buffers_test.cc',  'xkit LentBuffers'],
    ['xkit_theme',         'tests/unit/theme_test.cc',         'xkit Theme'],
    ['xkit_canvas',        'tests/unit/canvas_test.cc',        'xkit Canvas'],
    ['xkit_time_stretch',  'tests/unit/time_stretch_test.cc',  'xkit TimeStretch'],
    ['xkit_startup_sound', 'tests/unit/startup_sound_test.cc', 'xkit StartupSound'],
    ['xkit_decode_sound',  'tests/unit/decode_sound_test.cc',  'xkit DecodeSound'],
    ['xkit_theme_keep_dark','tests/unit/theme_keep_dark_test.cc','xkit ThemeKeepDark'],
  ]
    test(t[2],
      executable(t[0], t[1],
        include_directories : xkit_inc,
        dependencies        : [gtest_dep, xkit_dep],
      ),
      suite : 'unit',
    )
  endforeach

  # VideoDecoder, with a clip of its own (tests/data/tone.mp4: 1 s, 64x48, a 440 Hz tone).
  test('xkit VideoDecoder',
    executable('xkit_video_decoder', 'tests/unit/video_decoder_test.cc',
      include_directories : xkit_inc,
      dependencies        : [gtest_dep, xkit_dep],
      cpp_args            : ['-DXKIT_TEST_DATA="' + meson.current_source_dir() / 'tests' / 'data' + '"'],
    ),
    suite : 'unit',
  )

  # The media layer of our own (include/xkit/media: readers, sound decoders, colour, scaling,
  # resampling, the MP4 writer): headers only, each test a plain program. No ffmpeg in them;
  # where ffmpeg's answer is what's expected, it was taken when the test files were made
  # (tools/media/README.md).
  xkit_media_data = '-DXKIT_TEST_DATA="' + meson.current_source_dir() / 'tests' / 'data' + '"'
  foreach t : [
    ['files',       [dependency('libcrypto')]],
    ['mp3_frames',  []],
    ['mix',         []],
    ['write',       []],
    ['resample',    []],
    ['scale',       []],
    ['colour',      []],
    ['colour_back', []],
  ]
    test('xkit media ' + t[0],
      executable('xkit_media_' + t[0], 'tests/unit/media/' + t[0] + '_test.cc',
        include_directories : xkit_inc,
        dependencies        : t[1],
        cpp_args            : [xkit_media_data],
      ),
      suite : 'unit',
    )
  endforeach

  # Licences for protected media.
  test('xkit MediaLicence',
    executable('xkit_media_licence', ['tests/unit/media_licence_test.cc'],
      include_directories : xkit_inc,
      dependencies        : [gtest_dep, xkit_dep],
      cpp_args            : ['-DXKIT_TEST_DATA="' + meson.current_source_dir() / 'tests' / 'data' + '"'],
    ),
    suite : 'unit',
  )

  # The publisher's side: a film locked, its key shelved, fetched by licence from the server.
  xkit_publish_src = ['src/media_publish.cc']
  xkit_publish_deps = [xkit_dep] + ffmpeg_deps
  xkit_media_lock = executable('fbx-media-lock', ['tools/media_lock.cc'] + xkit_publish_src,
    include_directories : xkit_inc, dependencies : xkit_publish_deps)
  xkit_licence_server = executable('fbx-licence-server', ['tools/licence_server.cc'] + xkit_publish_src,
    include_directories : xkit_inc, dependencies : xkit_publish_deps)
  test('xkit MediaPublish',
    executable('xkit_media_publish', ['tests/unit/media_publish_test.cc'] + xkit_publish_src,
      include_directories : xkit_inc,
      dependencies        : [gtest_dep] + xkit_publish_deps,
      cpp_args            : ['-DXKIT_TEST_DATA="' + meson.current_source_dir() / 'tests' / 'data' + '"',
                             '-DXKIT_MEDIA_LOCK="' + xkit_media_lock.full_path() + '"',
                             '-DXKIT_LICENCE_SERVER="' + xkit_licence_server.full_path() + '"'],
    ),
    depends : [xkit_media_lock, xkit_licence_server],
    suite : 'unit',
  )

  # Runtime test: drives the real VulkanEngine and reads pixels back. Needs a GPU
  # (skips itself when Vulkan is unavailable), so it lives in the 'runtime' suite,
  # not 'unit'. Links vulkan explicitly since it constructs the engine directly
  # (vulkan_dep comes from the parent scope, defined before subdir('sdk/xkit')).
  test('xkit EngineRender',
    executable('xkit_engine_render', 'tests/runtime/engine_render_test.cc',
      include_directories : xkit_inc,
      dependencies        : [gtest_dep, xkit_dep, vulkan_dep],
    ),
    suite : 'runtime',
    # The engine loads compiled UI shaders (ui_*.spv), which are generated into
    # <builddir>/freebsdx.p by the main target. Point the engine at them so init()
    # succeeds no matter what the build directory is called.
    env : ['FREEBSDX_SHADER_DIR=' + meson.project_build_root() / 'freebsdx.p'],
  )

  # Not a test — a manual pixel-proof tool for the dogfooded widgets
  # (Expander/Stepper/DatePicker). Renders them through the real engine and dumps
  # /tmp/dogfood.ppm. Run with FREEBSDX_SHADER_DIR pointed at the shader dir.
  executable('xkit_dogfood_render', 'tests/runtime/dogfood_render.cc',
    include_directories : xkit_inc,
    dependencies        : [xkit_dep, vulkan_dep],
  )

  # Not a test by itself — the app of the scenario "frame-pace": it draws again from
  # every frame and says how many times a second it was drawn.
  executable('xkit_frame_pace', 'tests/runtime/frame_pace.cc',
    include_directories : xkit_inc,
    dependencies        : [xkit_dep, vulkan_dep],
  )
  # The scenario canvas-exit's app: a canvas on the card, closed after twenty frames.
  executable('xkit_card_probe', 'tests/runtime/card_probe.cc',
    include_directories : xkit_inc,
    dependencies        : [xkit_dep, vulkan_dep],
  )
  # The scenario app-keys' app (scripts/e2e/system.py): it says every key setOnKey gives it.
  executable('xkit_key_probe', 'tests/runtime/key_probe.cc',
    include_directories : xkit_inc,
    dependencies        : [xkit_dep, vulkan_dep],
  )
endif
