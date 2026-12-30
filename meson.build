project('ccdesk', ['c', 'cpp'],
  version : '1.0.2',
  default_options : ['cpp_std=c++23', 'c_std=gnu11', 'buildtype=release',
                     'b_ndebug=if-release', 'warning_level=1'])

cc = meson.get_compiler('c')
tp = 'third_party'

win = host_machine.system() == 'windows'

# GLFW
glfw_src = files(
  tp/'glfw/src/context.c', tp/'glfw/src/init.c', tp/'glfw/src/input.c',
  tp/'glfw/src/monitor.c', tp/'glfw/src/platform.c', tp/'glfw/src/vulkan.c',
  tp/'glfw/src/window.c', tp/'glfw/src/egl_context.c', tp/'glfw/src/osmesa_context.c',
  tp/'glfw/src/null_init.c', tp/'glfw/src/null_monitor.c',
  tp/'glfw/src/null_window.c', tp/'glfw/src/null_joystick.c')
if win
  glfw_src += files(
    tp/'glfw/src/win32_module.c', tp/'glfw/src/win32_time.c', tp/'glfw/src/win32_thread.c',
    tp/'glfw/src/win32_init.c', tp/'glfw/src/win32_joystick.c', tp/'glfw/src/win32_monitor.c',
    tp/'glfw/src/win32_window.c', tp/'glfw/src/wgl_context.c')
  glfw_defs = ['-D_GLFW_WIN32', '-DUNICODE', '-D_UNICODE', '-w']
else
  glfw_src += files(tp/'glfw/src/glx_context.c',
    tp/'glfw/src/posix_module.c', tp/'glfw/src/posix_time.c', tp/'glfw/src/posix_thread.c',
    tp/'glfw/src/posix_poll.c', tp/'glfw/src/x11_init.c', tp/'glfw/src/x11_monitor.c',
    tp/'glfw/src/x11_window.c', tp/'glfw/src/xkb_unicode.c', tp/'glfw/src/linux_joystick.c')
  glfw_defs = ['-D_GLFW_X11', '-D_DEFAULT_SOURCE', '-w']
endif
glfw = static_library('glfw', glfw_src, c_args : glfw_defs,
  include_directories : include_directories(tp/'xinerama', tp/'glfw/include'))

# compression and encryption for the PC link
zstd = static_library('zstd', files(tp/'zstd/zstd.c'), c_args : ['-w', '-O3'])
mono = static_library('mono', files(tp/'monocypher/monocypher.c'), c_args : ['-w'])

# QuickJS runs MathJax for LaTeX
qjs = static_library('qjs',
  files(tp/'quickjs/quickjs.c', tp/'quickjs/dtoa.c', tp/'quickjs/libregexp.c', tp/'quickjs/libunicode.c'),
  c_args : ['-w', '-D_GNU_SOURCE'])

# SVG
pluto_src = files(
  tp/'plutovg/source/plutovg-blend.c', tp/'plutovg/source/plutovg-canvas.c',
  tp/'plutovg/source/plutovg-font.c', tp/'plutovg/source/plutovg-ft-math.c',
  tp/'plutovg/source/plutovg-ft-raster.c', tp/'plutovg/source/plutovg-ft-stroker.c',
  tp/'plutovg/source/plutovg-matrix.c', tp/'plutovg/source/plutovg-paint.c',
  tp/'plutovg/source/plutovg-path.c', tp/'plutovg/source/plutovg-rasterize.c',
  tp/'plutovg/source/plutovg-surface.c')
luna_src = files(
  tp/'lunasvg/source/graphics.cpp', tp/'lunasvg/source/lunasvg.cpp', tp/'lunasvg/source/svgelement.cpp',
  tp/'lunasvg/source/svggeometryelement.cpp', tp/'lunasvg/source/svglayoutstate.cpp',
  tp/'lunasvg/source/svgpaintelement.cpp', tp/'lunasvg/source/svgparser.cpp',
  tp/'lunasvg/source/svgproperty.cpp', tp/'lunasvg/source/svgrenderstate.cpp',
  tp/'lunasvg/source/svgtextelement.cpp')
svg = static_library('svg', pluto_src + luna_src,
  c_args : ['-w', '-DPLUTOVG_BUILD', '-DPLUTOVG_BUILD_STATIC'],
  cpp_args : ['-w', '-DLUNASVG_BUILD', '-DLUNASVG_BUILD_STATIC', '-DPLUTOVG_BUILD_STATIC'],
  include_directories : include_directories(tp/'plutovg/include', tp/'plutovg/source',
                                            tp/'lunasvg/include', tp/'lunasvg/source'))

# terminal
vt_src = []
foreach f : ['encoding', 'keyboard', 'mouse', 'parser', 'pen', 'screen', 'state', 'unicode', 'vterm']
  vt_src += files(tp/'vterm/src/' + f + '.c')
endforeach
vterm = static_library('vterm', vt_src, c_args : ['-w'], include_directories : include_directories(tp/'vterm/include'))

# Markdown
md4c = static_library('md4c', files(tp/'md4c/src/md4c.c', tp/'md4c/src/md4c-html.c', tp/'md4c/src/entity.c'), c_args : ['-w'])

# UI
imgui_defs = ['-DIMGUI_USE_WCHAR32', '-DIMGUI_ENABLE_FREETYPE', '-DIMGUI_DEFINE_MATH_OPERATORS']
if win
  ftb = tp/'freetype/src'
  ftinc = include_directories(tp/'freetype/include')
  ftlib = static_library('freetype', files(ftb/'autofit/autofit.c', ftb/'base/ftbase.c', ftb/'base/ftbbox.c',
      ftb/'base/ftbitmap.c', ftb/'base/ftdebug.c', ftb/'base/ftglyph.c', ftb/'base/ftinit.c', ftb/'base/ftmm.c',
      ftb/'base/ftstroke.c', ftb/'base/ftsynth.c', ftb/'base/ftsystem.c', ftb/'cff/cff.c', ftb/'psaux/psaux.c',
      ftb/'pshinter/pshinter.c', ftb/'psnames/psnames.c', ftb/'raster/raster.c', ftb/'sfnt/sfnt.c',
      ftb/'smooth/smooth.c', ftb/'truetype/truetype.c'),
    c_args : ['-w', '-DFT2_BUILD_LIBRARY'], include_directories : ftinc)
  ft = declare_dependency(link_with : ftlib, include_directories : ftinc)
else
  ft = dependency('freetype2')
  imgui_defs += '-DIMGUI_IMPL_OPENGL_ES3'
endif
imgui = static_library('imgui',
  files(tp/'imgui/imgui.cpp', tp/'imgui/imgui_draw.cpp', tp/'imgui/imgui_tables.cpp',
        tp/'imgui/imgui_widgets.cpp', tp/'imgui/imgui_demo.cpp',
        tp/'imgui/backends/imgui_impl_glfw.cpp', tp/'imgui/backends/imgui_impl_opengl3.cpp',
        tp/'imgui/misc/freetype/imgui_freetype.cpp', tp/'imgui/misc/cpp/imgui_stdlib.cpp',
        tp/'implot/implot.cpp', tp/'implot/implot_items.cpp'),
  cpp_args : ['-w'] + imgui_defs,
  include_directories : include_directories(tp/'imgui', tp/'imgui/backends', tp/'glfw/include', tp/'implot'),
  dependencies : [ft])

# CCDesk
app_src = files(
  'src/accounts.cpp', 'src/app.cpp', 'src/avatar.cpp', 'src/board.cpp', 'src/cad_view.cpp', 'src/coach.cpp',
  'src/drafts.cpp', 'src/extras.cpp', 'src/features.cpp', 'src/git.cpp', 'src/glb.cpp', 'src/highlight.cpp',
  'src/images.cpp', 'src/machines.cpp', 'src/main.cpp', 'src/markdown.cpp', 'src/mathtex.cpp', 'src/net.cpp',
  'src/next.cpp', 'src/optional.cpp', 'src/overnight.cpp', 'src/panes.cpp', 'src/proc.cpp',
  'src/progress.cpp', 'src/remote.cpp', 'src/remote_ts.cpp', 'src/bundle.cpp', 'src/session.cpp', 'src/spacing.cpp',
  'src/store.cpp', 'src/streak.cpp', 'src/term_vt.cpp', 'src/theme.cpp', 'src/today.cpp', 'src/tokens.cpp',
  'src/tools.cpp', 'src/ui_chat.cpp', 'src/ui_help.cpp', 'src/ui_kit.cpp', 'src/ui_library.cpp',
  'src/ui_media.cpp', 'src/ui_plugins.cpp', 'src/ui_projects.cpp', 'src/ui_prompts.cpp', 'src/ui_search.cpp',
  'src/ui_settings.cpp', 'src/ui_side.cpp', 'src/ui_theme.cpp', 'src/ui_usage.cpp', 'src/ui_wizard.cpp',
  'src/update.cpp', 'src/util.cpp', 'src/workflow.cpp', 'third_party/qrcodegen/qrcodegen.cpp')

app_args = imgui_defs + ['-DLUNASVG_BUILD_STATIC', '-DPLUTOVG_BUILD_STATIC',
  '--embed-dir=' + meson.current_source_dir() / 'assets',
  '-Wno-unused-parameter', '-Wno-missing-field-initializers', '-Wno-c23-extensions']
app_src += vcs_tag(command : ['git', 'describe', '--tags', '--always'],
  input : 'src/version.h.in', output : 'version.h', fallback : 'source')
app_inc = include_directories('src', tp/'qrcodegen', tp/'imgui', tp/'imgui/backends', tp/'imgui/misc/cpp',
  tp/'implot', tp/'glfw/include', tp/'nlohmann', tp/'stb', tp/'md4c/src', tp/'quickjs',
  tp/'lunasvg/include', tp/'plutovg/include', tp/'zstd', tp/'monocypher', tp/'vterm/include')
app_link = [imgui, glfw, qjs, svg, md4c, zstd, mono, vterm]
if win
  app_src += files('src/plat_win.cpp')
  app_src += import('windows').compile_resources('win/ccdesk.rc', depend_files : files('win/ccdesk.manifest', 'win/ccdesk.ico'))
  app_args += ['-include', meson.current_source_dir() / 'src/compat_win.h', '-D_WIN32_WINNT=0x0A00', '-DNTDDI_VERSION=0x0A000007', '-DNOMINMAX',
               '-DWIN32_LEAN_AND_MEAN', '-Wno-deprecated-declarations', '-Wno-ignored-attributes']
  executable('ccdesk', app_src, cpp_args : app_args, link_with : app_link, win_subsystem : 'windows',
    include_directories : [app_inc, include_directories(tp/'glfw/deps')], link_args : ['-static'],
    dependencies : [ft, dependency('threads')] + [cc.find_library('gdi32'), cc.find_library('ws2_32'), cc.find_library('iphlpapi'),
      cc.find_library('winmm'), cc.find_library('shell32'), cc.find_library('ole32'), cc.find_library('dwmapi'),
      cc.find_library('uuid'), cc.find_library('dbghelp'), cc.find_library('opengl32'), cc.find_library('bcrypt')])
else
  app_src += files('src/plat_posix.cpp')
  executable('ccdesk', app_src, cpp_args : app_args,
    include_directories : app_inc, link_with : app_link,
    dependencies : [ft, dependency('threads'), cc.find_library('m'), cc.find_library('dl'), cc.find_library('asound'),
                    cc.find_library('GLESv2'), cc.find_library('EGL'), cc.find_library('X11')],
    install : true)
  install_data('data/ccdesk.desktop', install_dir : get_option('datadir') / 'applications')
  install_data('data/ccdesk.png', install_dir : get_option('datadir') / 'icons/hicolor/128x128/apps')
endif
