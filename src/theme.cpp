#include "theme.h"

#include <algorithm>
#include <cmath>

#include "implot.h"
#include "implot_internal.h"
#include "misc/freetype/imgui_freetype.h"
#include "plat.h"
#include "util.h"

static const unsigned char kInter[] = {
#embed "fonts/Inter_18pt-Regular.ttf"
};
static const unsigned char kInterMed[] = {
#embed "fonts/Inter_18pt-Medium.ttf"
};
static const unsigned char kInterSemi[] = {
#embed "fonts/Inter_18pt-SemiBold.ttf"
};
static const unsigned char kInterBold[] = {
#embed "fonts/Inter_18pt-Bold.ttf"
};
static const unsigned char kMono[] = {
#embed "fonts/DejaVuSansMono.ttf"
};
static const unsigned char kMonoBold[] = {
#embed "fonts/DejaVuSansMono-Bold.ttf"
};
static const unsigned char kIcons[] = {
#embed "fonts/SymbolsNerdFont-Regular.ttf"
};

Fonts F;

namespace theme {
float scale = 2.0f;
float text_pt = 15.0f;
bool compact = false;
float text_size() { return S(text_pt); }

#define RGB(r, g, b) IM_COL32(r, g, b, 255)
ImU32 bg = RGB(0x15, 0x15, 0x18);
ImU32 panel = RGB(0x1b, 0x1b, 0x1f);
ImU32 panel2 = RGB(0x20, 0x20, 0x25);
ImU32 raised = RGB(0x27, 0x27, 0x2d);
ImU32 hover = RGB(0x2f, 0x2f, 0x37);
ImU32 border = RGB(0x33, 0x33, 0x3b);
ImU32 text = RGB(0xe8, 0xe6, 0xe3);
ImU32 dim = RGB(0xa3, 0xa1, 0xa8);
ImU32 faint = RGB(0x6e, 0x6d, 0x76);
ImU32 accent = RGB(0xd9, 0x77, 0x57);
ImU32 accent_soft = IM_COL32(0xd9, 0x77, 0x57, 0x2e);
ImU32 ok = RGB(0x6d, 0xc0, 0x8a);
ImU32 warn = RGB(0xe6, 0xb4, 0x50);
ImU32 bad = RGB(0xe8, 0x6a, 0x6a);
ImU32 code_bg = RGB(0x11, 0x11, 0x14);
ImU32 user_bubble = RGB(0x2a, 0x29, 0x30);
ImU32 link = RGB(0x8c, 0xb4, 0xf5);
ImU32 sel = IM_COL32(0xd9, 0x77, 0x57, 0x55);

ImVec4 v4(ImU32 c) { return ImGui::ColorConvertU32ToFloat4(c); }

ImU32 alpha(ImU32 c, float a) {
  ImVec4 v = v4(c);
  v.w *= a;
  return ImGui::ColorConvertFloat4ToU32(v);
}

ImU32 mix(ImU32 a, ImU32 b, float t) {
  ImVec4 x = v4(a), y = v4(b);
  return ImGui::ColorConvertFloat4ToU32(
      ImVec4(x.x + (y.x - x.x) * t, x.y + (y.y - x.y) * t, x.z + (y.z - x.z) * t, x.w + (y.w - x.w) * t));
}

ImU32 usage_color(double pct) {
  if (pct < 0) return faint;
  return pct < 70 ? ok : pct < 90 ? warn : bad;
}

ImU32 account_color(int idx) {
  static const int t[] = {1, 0, 2, 3, 6};
  return tints[t[((idx % 5) + 5) % 5]];
}

void load_fonts(float sc) {
  ImGuiIO& io = ImGui::GetIO();
  io.Fonts->Clear();
  io.Fonts->FontLoaderFlags = ImGuiFreeTypeLoaderFlags_LightHinting;
  float size = 15.0f * sc;

  auto add = [&](const unsigned char* data, size_t len, bool icons) {
    ImFontConfig cfg;
    cfg.FontDataOwnedByAtlas = false;
    cfg.OversampleH = 1;
    ImFont* f = io.Fonts->AddFontFromMemoryTTF((void*)data, (int)len, size, &cfg);
    if (icons) {
      ImFontConfig ic;
      ic.FontDataOwnedByAtlas = false;
      ic.MergeMode = true;
      ic.GlyphOffset = ImVec2(0, 0.5f * sc);
      io.Fonts->AddFontFromMemoryTTF((void*)kIcons, (int)sizeof kIcons, size, &ic);
      std::string emoji = plat::emoji_font();
      if (!emoji.empty()) {
        ImFontConfig ec;
        ec.MergeMode = true;
        ec.FontLoaderFlags = ImGuiFreeTypeLoaderFlags_LoadColor;
        io.Fonts->AddFontFromFileTTF(emoji.c_str(), size, &ec);
      }
    }
    return f;
  };
  F.ui = add(kInter, sizeof kInter, true);
  F.medium = add(kInterMed, sizeof kInterMed, true);
  F.semi = add(kInterSemi, sizeof kInterSemi, true);
  F.bold = add(kInterBold, sizeof kInterBold, true);
  F.mono = add(kMono, sizeof kMono, true);
  F.mono_bold = add(kMonoBold, sizeof kMonoBold, false);
}

void apply_style(float sc) {
  ImGuiStyle& s = ImGui::GetStyle();
  s = ImGuiStyle();
  s.WindowPadding = ImVec2(14, 12);
  s.FramePadding = ImVec2(10, 6);
  s.ItemSpacing = ImVec2(8, 7);
  s.ItemInnerSpacing = ImVec2(7, 5);
  s.CellPadding = ImVec2(8, 5);
  if (compact) {
    s.WindowPadding = ImVec2(10, 8);
    s.FramePadding = ImVec2(7, 4);
    s.ItemSpacing = ImVec2(6, 4);
    s.CellPadding = ImVec2(6, 3);
  }
  s.ScrollbarSize = 10;
  s.GrabMinSize = 10;
  s.WindowRounding = 10;
  s.ChildRounding = 8;
  s.FrameRounding = 7;
  s.PopupRounding = 12;
  s.ScrollbarRounding = 6;
  s.GrabRounding = 6;
  s.TabRounding = 7;
  s.SelectableRounding = 7;  // list rows have round corners everywhere
  s.MenuItemRounding = 6;
  s.WindowBorderSize = 1;
  s.ChildBorderSize = 1;
  s.PopupBorderSize = 1;
  s.FrameBorderSize = 0;
  s.WindowTitleAlign = ImVec2(0.5f, 0.5f);
  s.SeparatorTextBorderSize = 1;
  s.ScaleAllSizes(sc);
  s.FontSizeBase = 15.0f * sc;  // buttons and inputs follow a changed scale too, not only our own text

  ImVec4* c = s.Colors;
  c[ImGuiCol_Text] = v4(text);
  c[ImGuiCol_TextDisabled] = v4(faint);
  c[ImGuiCol_WindowBg] = v4(bg);
  c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
  c[ImGuiCol_PopupBg] = v4(panel2);
  c[ImGuiCol_Border] = v4(border);
  c[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);
  c[ImGuiCol_FrameBg] = v4(raised);
  c[ImGuiCol_FrameBgHovered] = v4(hover);
  c[ImGuiCol_FrameBgActive] = v4(mix(hover, accent, 0.15f));
  c[ImGuiCol_TitleBg] = v4(panel);
  c[ImGuiCol_TitleBgActive] = v4(panel);
  c[ImGuiCol_MenuBarBg] = v4(panel);
  c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
  c[ImGuiCol_ScrollbarGrab] = v4(alpha(text, 0.14f));
  c[ImGuiCol_ScrollbarGrabHovered] = v4(alpha(text, 0.24f));
  c[ImGuiCol_ScrollbarGrabActive] = v4(alpha(text, 0.32f));
  c[ImGuiCol_CheckMark] = v4(accent);
  c[ImGuiCol_SliderGrab] = v4(accent);
  c[ImGuiCol_SliderGrabActive] = v4(mix(accent, text, 0.2f));
  c[ImGuiCol_Button] = v4(raised);
  c[ImGuiCol_ButtonHovered] = v4(hover);
  c[ImGuiCol_ButtonActive] = v4(mix(hover, accent, 0.2f));
  c[ImGuiCol_Header] = v4(raised);
  c[ImGuiCol_HeaderHovered] = v4(hover);
  c[ImGuiCol_HeaderActive] = v4(mix(hover, accent, 0.15f));
  c[ImGuiCol_Separator] = v4(border);
  c[ImGuiCol_SeparatorHovered] = v4(accent);
  c[ImGuiCol_SeparatorActive] = v4(accent);
  c[ImGuiCol_ResizeGrip] = ImVec4(0, 0, 0, 0);
  c[ImGuiCol_ResizeGripHovered] = v4(alpha(accent, 0.5f));
  c[ImGuiCol_ResizeGripActive] = v4(accent);
  c[ImGuiCol_Tab] = v4(panel);
  c[ImGuiCol_TabHovered] = v4(hover);
  c[ImGuiCol_TabSelected] = v4(raised);
  c[ImGuiCol_TabSelectedOverline] = v4(accent);
  c[ImGuiCol_TableHeaderBg] = v4(panel2);
  c[ImGuiCol_TableBorderStrong] = v4(border);
  c[ImGuiCol_TableBorderLight] = v4(alpha(border, 0.6f));
  c[ImGuiCol_TableRowBg] = ImVec4(0, 0, 0, 0);
  c[ImGuiCol_TableRowBgAlt] = v4(alpha(text, 0.025f));
  c[ImGuiCol_TextSelectedBg] = v4(sel);
  c[ImGuiCol_NavCursor] = v4(accent);
  c[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, is_light ? 0.35f : 0.55f);
  c[ImGuiCol_PlotHistogram] = v4(accent);

  ImPlotStyle& ps = ImPlot::GetStyle();
  ImPlot::StyleColorsDark();
  ps.Colors[ImPlotCol_FrameBg] = ImVec4(0, 0, 0, 0);
  ps.Colors[ImPlotCol_PlotBg] = v4(alpha(text, 0.02f));
  ps.Colors[ImPlotCol_PlotBorder] = ImVec4(0, 0, 0, 0);
  ps.Colors[ImPlotCol_LegendBg] = v4(alpha(panel2, 0.9f));
  ps.Colors[ImPlotCol_LegendBorder] = v4(border);
  ps.Colors[ImPlotCol_AxisGrid] = v4(alpha(text, 0.07f));
  ps.Colors[ImPlotCol_AxisText] = v4(dim);
  ps.PlotPadding = ImVec2(10 * sc, 10 * sc);
  ps.PlotDefaultSize = ImVec2(600 * sc, 300 * sc);
  for (int i : {ImPlotCol_LegendText, ImPlotCol_TitleText, ImPlotCol_InlayText}) ps.Colors[i] = v4(text);
  ps.Colors[ImPlotCol_AxisBgHovered] = v4(alpha(text, 0.08f));
  ps.Colors[ImPlotCol_AxisBgActive] = v4(alpha(text, 0.12f));
  ps.Colors[ImPlotCol_Selection] = v4(accent);
  ps.Colors[ImPlotCol_Crosshairs] = v4(alpha(text, 0.5f));
  static const int many[] = {0, 2, 3, 6, 4, 5}, grey[] = {1, 6, 3, 2, 4, 8};
  ImU32 series[7] = {accent};
  for (int i = 0; i < 6; i++) series[i + 1] = tints[(scheme().icons == IconsGrey ? grey : many)[i]];
  static ImPlotColormap map = -1;
  if (map < 0) map = ImPlot::AddColormap("CCDesk", series, 7);
  for (int i = 0; i < 7; i++) ImPlot::GetCurrentContext()->ColormapData.SetKeyColor(map, i, series[i]);
  ImPlot::BustColorCache();
  ImPlot::GetStyle().Colormap = map;
  style_dirty = false;
}

int scheme_gen = 0;
bool style_dirty = false, is_light = false;
ImU32 on_accent = RGB(0x1c, 0x12, 0x0f), code_text = RGB(0xe0, 0xae, 0x9d), sel_text = IM_COL32(0x4a, 0x7d, 0xd8, 0x70);
ImU32 syntax[11], term_colors[16];
static const unsigned kMany[10] = {0x6ca6f5, 0xe89a5c, 0xa88bf0, 0x6fc48d, 0xe583b4, 0x4fc0c6, 0xdcba52, 0xe47d7d, 0x9dc25e, 0x7f95f0};
ImU32 tints[10];
static Scheme g_scheme;

ImU32 rgb(unsigned v) { return RGB((v >> 16) & 255, (v >> 8) & 255, v & 255); }
unsigned hex(ImU32 c) { return (c & 255) << 16 | (c & 0xff00) | ((c >> 16) & 255); }

static float lum(ImU32 c) {
  auto ch = [&](int shift) {
    float v = (float)((c >> shift) & 255) / 255.0f;
    return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
  };
  return 0.2126f * ch(0) + 0.7152f * ch(8) + 0.0722f * ch(16);
}
float contrast(ImU32 a, ImU32 b) {
  float x = lum(a), y = lum(b);
  return (std::max(x, y) + 0.05f) / (std::min(x, y) + 0.05f);
}
ImU32 readable(ImU32 c, ImU32 on, float min) {
  ImU32 to = lum(on) > 0.18f ? IM_COL32_BLACK : IM_COL32_WHITE;
  for (float t = 0; t < 1; t += 0.05f)
    if (ImU32 m = mix(c, to, t); contrast(m, on) >= min) return m;
  return to;
}
static bool light_bg(unsigned v) { return ((v >> 16) & 255) + ((v >> 8) & 255) + (v & 255) > 382; }

static void plain_status(Scheme& l) {
  bool lt = light_bg(l.c[cBg]), calm = l.icons >= IconsTwo;
  auto set = [&](int r, unsigned v) {
    if (!(l.pinned >> r & 1)) l.c[r] = v;
  };
  set(cOk, lt ? calm ? 0x4a7d5c : 0x2e8b57 : calm ? 0x7fb08d : 0x6dc08a);
  set(cWarn, lt ? calm ? 0x8f6c28 : 0xb57a10 : calm ? 0xcfae6a : 0xe6b450);
  set(cBad, lt ? calm ? 0xb0504a : 0xc0392b : calm ? 0xd9827d : 0xe86a6a);
}

void derive_status(Scheme& l) {
  if (l.icons < IconsTwo) return plain_status(l);
  ImU32 b = rgb(l.c[cBg]), t = rgb(l.c[cText]), on = rgb(l.c[cPanel2]), a = readable(rgb(l.c[cAccent]), on, 4.5f);
  ImU32 good = l.icons == IconsTwo ? rgb(l.second) : mix(a, b, 0.3f), warning = mix(a, t, 0.38f), problem = mix(a, t, 0.72f);
  if (contrast(a, t) < 1.7f) good = l.icons == IconsTwo ? good : mix(a, b, 0.5f), warning = mix(a, b, 0.25f), problem = t;
  auto set = [&](int r, ImU32 v, float min) {
    if (!(l.pinned >> r & 1)) l.c[r] = hex(readable(v, on, min));
  };
  set(cOk, good, 3.6f), set(cWarn, warning, 4.5f), set(cBad, problem, 4.5f);
}

void derive(Scheme& l, bool surfaces) {
  ImU32 b = rgb(l.c[cBg]), a = rgb(l.c[cAccent]);
  bool lt = light_bg(l.c[cBg]), calm = l.icons >= IconsTwo;
  auto set = [&](int r, ImU32 v) {
    if (!(l.pinned >> r & 1)) l.c[r] = hex(v);
  };
  if (surfaces) {
    if (contrast(rgb(l.c[cText]), b) < 4.5f) l.c[cText] = lt ? 0x24211e : 0xe8e6e3;
    ImU32 t = rgb(l.c[cText]);
    auto step = [&](int r, float dark, float light) { set(r, mix(b, t, lt ? light : dark)); };
    step(cPanel, 0.03f, 0.043f), step(cPanel2, 0.052f, 0.08f), step(cRaised, 0.086f, 0.124f), step(cHover, 0.125f, 0.171f);
    step(cBorder, 0.143f, 0.186f), step(cDim, 0.67f, 0.73f), step(cFaint, 0.43f, 0.5f), step(cBubble, 0.1f, 0.095f);
    set(cCode, lt ? mix(b, t, 0.048f) : mix(b, IM_COL32_BLACK, 0.2f));
    if (!calm) set(cLink, rgb(lt ? 0x2f62c4 : 0x8cb4f5));
  }
  if (l.icons == IconsGrey) set(cLink, rgb(lt ? 0x46628c : 0x9fb4cc));
  else if (calm) set(cLink, readable(l.icons == IconsTwo ? rgb(l.second) : mix(a, rgb(l.c[cText]), 0.3f), b, 4.5f));
  if (surfaces || calm) derive_status(l);
}

const char* const kThemeNames[kThemes] = {"Ember", "Midnight", "Forest", "Nord", "Mono", "Light", "Rose", "Sand", "Clay", "Ocean", "Plum", "Paper"};

Scheme preset(int idx) {
  static const unsigned full[][kRoles] = {
      {0x151518, 0x1b1b1f, 0x202025, 0x27272d, 0x2f2f37, 0x33333b, 0xe8e6e3, 0xa3a1a8, 0x6e6d76, 0xd97757, 0x111114, 0x2a2930, 0x8cb4f5, 0x6dc08a, 0xe6b450, 0xe86a6a},
      {0x0f1320, 0x141a2a, 0x1a2133, 0x212a40, 0x2a3550, 0x2c3650, 0xe3e8f4, 0x9aa6c2, 0x66708a, 0x7aa2f7, 0x0b0f1a, 0x1e2740, 0x89ddff, 0x6dc08a, 0xe6b450, 0xe86a6a},
      {0x121713, 0x171e18, 0x1c241d, 0x232d24, 0x2b382d, 0x2e3a30, 0xe2ebe0, 0x9fb09c, 0x6b7a69, 0x8fbf6a, 0x0e120f, 0x223024, 0xa9cf8e, 0x7fb08d, 0xcfae6a, 0xd9827d},
      {0x2e3440, 0x333a47, 0x3b4252, 0x434c5e, 0x4c566a, 0x4c566a, 0xeceff4, 0xc0c7d4, 0x8790a3, 0x88c0d0, 0x272c36, 0x3b4252, 0x81a1c1, 0xa3be8c, 0xebcb8b, 0xe08b93},
      {0x111111, 0x181818, 0x1e1e1e, 0x262626, 0x303030, 0x333333, 0xeeeeee, 0xa8a8a8, 0x707070, 0xdddddd, 0x0b0b0b, 0x2a2a2a, 0x9fb4cc, 0x8fb59a, 0xc9b27c, 0xd28d88},
      {0xf6f5f2, 0xedebe6, 0xe5e3dd, 0xdcd9d2, 0xd2cec6, 0xcfcbc2, 0x24211e, 0x5d5953, 0x8f8a82, 0xc2603e, 0xeceae4, 0xe2ded6, 0x2f62c4, 0x2e8b57, 0xb57a10, 0xc0392b},
      {0x191724, 0x1f1d2e, 0x252338, 0x2d2a42, 0x37334f, 0x3b3753, 0xe6e1f3, 0xa5a0c0, 0x6f6a8a, 0xeb7f9f, 0x14121d, 0x2b2840, 0xc4a7e7, 0x7fc8a0, 0xf6c177, 0xee7272},
  };
  Scheme l;
  auto from = [&](unsigned b, unsigned t, unsigned a, int icons, unsigned second = 0) {
    l.c[cBg] = b, l.c[cText] = t, l.c[cAccent] = a, l.icons = icons;
    if (second) l.second = second;
    derive(l);
    plain_status(l);
  };
  if (idx < 0 || idx >= kThemes) idx = 0;
  if (idx <= 6) std::copy(full[idx], full[idx] + kRoles, l.c), l.icons = idx == 2 ? IconsOne : idx == 3 ? IconsSoft : idx == 4 ? IconsGrey : IconsMany;
  else if (idx == 7) from(0xf7efde, 0x3a3025, 0xb5602c, IconsMany);
  else if (idx == 8) from(0x1a1613, 0xece5dd, 0xd97757, IconsOne);
  else if (idx == 9) from(0x0e171b, 0xe0eaed, 0x55b3d6, IconsTwo, 0x6fcdb0);
  else if (idx == 10) from(0x18141d, 0xebe5f0, 0xb48be3, IconsOne);
  else from(0xf5f5f4, 0x262626, 0x3d3d3d, IconsGrey);
  return l;
}

void tints_of(const Scheme& l, ImU32 out[10]) {
  ImU32 b = rgb(l.c[cBg]), t = rgb(l.c[cText]), d = rgb(l.c[cDim]), a = rgb(l.c[cAccent]), p2 = rgb(l.c[cPanel2]);
  bool lt = light_bg(l.c[cBg]);
  static const float one[10] = {0.32f, 0, -0.2f, 0.52f, 0.14f, 0.42f, -0.38f, 0.24f, 0.62f, -0.12f}, two[10] = {0, 0, 0.42f, 0.42f, 0.2f, 0.2f, -0.3f, -0.3f, 0.6f, 0.6f};
  for (int i = 0; i < 10; i++) {
    ImU32 m = rgb(kMany[i]), r;
    if (l.icons <= IconsSoft) {
      r = lt ? mix(m, IM_COL32_BLACK, 0.32f) : m;
      if (l.icons == IconsSoft) r = mix(r, d, 0.45f);
    } else {
      ImU32 base = l.icons == IconsGrey ? d : l.icons == IconsTwo && i % 2 == 0 ? rgb(l.second) : a;
      float k = l.icons == IconsTwo ? two[i] : one[i];
      r = mix(base, k < 0 ? b : t, std::fabs(k));
    }
    out[i] = readable(r, p2, 2.4f);
  }
}

const Scheme& scheme() { return g_scheme; }

void set_scheme(const Scheme& l) {
  g_scheme = l;
  ImU32* to[kRoles] = {&bg, &panel, &panel2, &raised, &hover, &border, &text, &dim, &faint, &accent, &code_bg, &user_bubble, &link, &ok, &warn, &bad};
  for (int i = 0; i < kRoles; i++) *to[i] = rgb(l.c[i]);
  is_light = light_bg(l.c[cBg]);
  text = readable(text, bg, 3);
  accent_soft = alpha(accent, 0.18f);
  sel = alpha(accent, 0.33f);
  tints_of(l, tints);

  ImU32 on_dark = mix(accent, IM_COL32_BLACK, 0.87f);
  on_accent = contrast(on_dark, accent) >= contrast(IM_COL32_WHITE, accent) ? on_dark : IM_COL32_WHITE;
  bool many = l.icons <= IconsSoft;
  sel_text = many ? alpha(mix(tints[0], IM_COL32_BLACK, is_light ? 0 : 0.25f), 0.44f) : sel;
  code_text = readable(mix(accent, text, 0.45f), bg, 4.5f);

  static const unsigned syn[11] = {0xc792ea, 0xe5c07b, 0x98c379, 0xf78c6c, 0x6a7280, 0x82aaff, 0x9aa5b5, 0x89ddff, 0x8fd18f, 0xef8a8a, 0xdcdfe4};
  ImU32 two = l.icons == IconsTwo ? link : accent;
  const ImU32 calm[11] = {accent, mix(two, text, 0.55f), mix(two, text, 0.35f), mix(accent, text, 0.3f), faint, mix(accent, text, 0.6f), dim, mix(two, dim, 0.5f), ok, bad, text};
  for (int i = 0; i < 11; i++) {
    ImU32 c = many ? i == 4 && is_light ? faint : i == 10 && is_light ? text : rgb(syn[i]) : l.icons == IconsGrey && i != 8 && i != 9 ? mix(calm[i], dim, 0.25f) : calm[i];
    if (l.icons == IconsSoft && i < 8) c = mix(c, dim, 0.3f);
    syntax[i] = readable(c, code_bg, i == 4 ? 3.0f : 4.5f);
  }
  // programs choose colours by name, so they keep their meaning
  static const unsigned dark16[16] = {0x3a3a40, 0xe5605f, 0x7ec07a, 0xe0b35a, 0x6c9bf5, 0xc586d8, 0x5cc0c7, 0xd6d6d6, 0x77777f, 0xff8583, 0x9fe09b, 0xf5cf7d, 0x92b7ff, 0xdfa6ee, 0x86dfe5, 0xffffff};
  static const unsigned light16[16] = {0x24211e, 0xb3362f, 0x2d7d3f, 0x8a6109, 0x2f62c4, 0x8a3f9e, 0x14707f, 0x6a665f, 0x7d7870, 0xcf4a40, 0x33884a, 0x9a6f10, 0x3f78dd, 0xa150b5, 0x1b8496, 0x24211e};
  float soft = l.icons == IconsMany ? 0 : l.icons == IconsGrey ? 0.7f : 0.35f;
  for (int i = 0; i < 16; i++) {
    ImU32 c = rgb((is_light ? light16 : dark16)[i]);
    term_colors[i] = i % 8 == 0 || i % 8 == 7 ? c : readable(mix(c, dim, soft), code_bg, 3);
  }
  scheme_gen++;
  style_dirty = true;
}

void set_compact(bool on) {
  compact = on;
  text_pt = on ? 13.0f : 15.0f;
  apply_style(scale);
}
}  // namespace theme
