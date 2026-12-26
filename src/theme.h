#pragma once
#include "imgui.h"

struct Fonts {
  ImFont* ui = nullptr;
  ImFont* medium = nullptr;
  ImFont* semi = nullptr;
  ImFont* bold = nullptr;
  ImFont* mono = nullptr;
  ImFont* mono_bold = nullptr;
};
extern Fonts F;

namespace theme {
extern float scale;
inline float S(float v) { return v * scale; }
float text_size();
extern float text_pt;
extern bool compact;
void set_compact(bool on);
void load_fonts(float scale);
void apply_style(float scale);

extern ImU32 bg, panel, panel2, raised, hover, border, text, dim, faint, accent, accent_soft, ok, warn, bad,
    code_bg, user_bubble, link, sel;
ImVec4 v4(ImU32 c);
ImU32 alpha(ImU32 c, float a);
ImU32 mix(ImU32 a, ImU32 b, float t);
ImU32 usage_color(double pct);
ImU32 account_color(int idx);
float contrast(ImU32 a, ImU32 b);
ImU32 readable(ImU32 c, ImU32 on, float min);

enum Role { cBg, cPanel, cPanel2, cRaised, cHover, cBorder, cText, cDim, cFaint, cAccent, cCode, cBubble, cLink, cOk, cWarn, cBad, kRoles };
enum IconMode { IconsMany, IconsSoft, IconsTwo, IconsOne, IconsGrey, kIconModes };
struct Scheme {
  unsigned c[kRoles] = {};
  unsigned second = 0x6ca6f5;
  int icons = IconsMany;
  unsigned pinned = 0;
};
constexpr int kThemes = 12;
extern const char* const kThemeNames[kThemes];
Scheme preset(int idx);
void derive(Scheme& l, bool surfaces = true);
void derive_status(Scheme& l);
void set_scheme(const Scheme& l);
const Scheme& scheme();
void tints_of(const Scheme& l, ImU32 out[10]);
ImU32 rgb(unsigned hex);
unsigned hex(ImU32 c);
extern int scheme_gen;
extern bool style_dirty, is_light;
extern ImU32 tints[10];
extern ImU32 on_accent;
extern ImU32 code_text, sel_text;
extern ImU32 syntax[11];
extern ImU32 term_colors[16];
}  // namespace theme

#define IC_PLUS "\xef\x81\xa7"
#define IC_GEAR "\xef\x80\x93"
#define IC_CHART "\xef\x82\x80"
#define IC_USER "\xef\x80\x87"
#define IC_USERS "\xef\x83\x80"
#define IC_TERMINAL "\xef\x84\xa0"
#define IC_FOLDER "\xef\x81\xbb"
#define IC_FOLDER_OPEN "\xef\x81\xbc"
#define IC_COMMENT "\xef\x81\xb5"
#define IC_COMMENTS "\xef\x82\x86"
#define IC_CODE "\xef\x84\xa1"
#define IC_STOP "\xef\x81\x8d"
#define IC_SEND "\xef\x87\x98"
#define IC_BOLT "\xef\x83\xa7"
#define IC_CLOCK "\xef\x80\x97"
#define IC_REFRESH "\xef\x80\xa1"
#define IC_COPY "\xef\x83\x85"
#define IC_CHECK "\xef\x80\x8c"
#define IC_TIMES "\xef\x80\x8d"
#define IC_CHEV_DOWN "\xef\x81\xb8"
#define IC_CHEV_UP "\xef\x81\xb7"
#define IC_CHEV_RIGHT "\xef\x81\x94"
#define IC_CHEV_LEFT "\xef\x81\x93"
#define IC_SEARCH "\xef\x80\x82"
#define IC_FILE "\xef\x85\x9b"
#define IC_FILE_CODE "\xef\x87\x89"
#define IC_IMAGE "\xef\x80\xbe"
#define IC_EXTERNAL "\xef\x82\x8e"
#define IC_EXCHANGE "\xef\x83\xac"
#define IC_SIGN_IN "\xef\x82\x90"
#define IC_DOLLAR "\xef\x85\x95"
#define IC_CARD "\xef\x82\x9d"
#define IC_CALENDAR "\xef\x81\xb3"
#define IC_TASKS "\xef\x82\xae"
#define IC_LIST "\xef\x83\x8a"
#define IC_PENCIL "\xef\x81\x80"
#define IC_TRASH "\xef\x87\xb8"
#define IC_EYE "\xef\x81\xae"
#define IC_EYE_SLASH "\xef\x81\xb0"
#define IC_LIGHTBULB "\xef\x83\xab"
#define IC_SITEMAP "\xef\x83\xa8"
#define IC_MAGIC "\xef\x83\x90"
#define IC_ROCKET "\xef\x84\xb5"
#define IC_HISTORY "\xef\x87\x9a"
#define IC_CLIP "\xef\x83\x86"
#define IC_ARROW_RIGHT "\xef\x81\xa1"
#define IC_WARN "\xef\x81\xb1"
#define IC_INFO "\xef\x81\x9a"
#define IC_QUESTION "\xef\x84\xa8"
#define IC_LOCK "\xef\x80\xa3"
#define IC_SHIELD "\xef\x84\xb2"
#define IC_GLOBE "\xef\x82\xac"
#define IC_BOOK "\xef\x80\xad"
#define IC_PIN "\xef\x82\x8d"
#define IC_SLIDERS "\xef\x87\x9e"
#define IC_GAUGE "\xef\x83\xa4"
#define IC_HOURGLASS "\xef\x89\x94"
#define IC_BRANCH "\xef\x84\xa6"
#define IC_CUBE "\xef\x86\xb2"
#define IC_FLAG "\xef\x80\xa4"
#define IC_REPLY "\xef\x84\x92"
#define IC_ELLIPSIS "\xef\x85\x81"
#define IC_CIRCLE "\xef\x84\x91"
#define IC_CHECK_CIRCLE "\xef\x81\x98"
#define IC_TIMES_CIRCLE "\xef\x81\x97"
#define IC_EXCL_CIRCLE "\xef\x81\xaa"
#define IC_SPINNER "\xef\x84\x90"
#define IC_DOWNLOAD "\xef\x80\x99"
#define IC_PLAY "\xef\x81\x8b"
#define IC_PAUSE "\xef\x81\x8c"
#define IC_LINK "\xef\x83\x81"
#define IC_FILM "\xef\x80\x88"
#define IC_TARGET "\xef\x85\x80"
#define IC_HAND "\xef\x89\x96"
#define IC_SNOWFLAKE "\xef\x8b\x9c"
#define IC_INBOX "\xef\x80\x9c"
#define IC_FORWARD "\xef\x81\x8e"
#define IC_SIDEBAR "\xef\x83\x89"
#define IC_HANDSHAKE "\xef\x8a\xb5"
#define IC_DIAGRAM "\xef\x88\x80"
#define IC_KEY "\xef\x82\x84"
#define IC_PLUG "\xef\x87\xa6"
#define IC_FLASK "\xef\x83\x83"
#define IC_STAR "\xef\x80\x85"
#define IC_BRAIN "\xf3\xb0\xa7\x91"
#define IC_FILE_PDF "\xef\x87\x81"
#define IC_ARROW_UP "\xef\x81\xa2"
#define IC_SQUARE "\xef\x82\x96"
#define IC_HIGHLIGHT "\xef\x87\xbc"
#define IC_CROP "\xef\x84\xa5"
#define IC_UNDO "\xef\x83\xa2"
#define IC_DESKTOP "\xef\x84\x88"
#define IC_CAMERA "\xef\x80\xb0"
#define IC_CLIPBOARD "\xef\x83\xaa"
#define IC_BOOKMARK "\xef\x80\xae"
#define IC_GIT "\xef\x87\x93"
#define IC_REDO "\xef\x80\x9e"
#define IC_TAG "\xef\x80\xab"
#define IC_ARCHIVE "\xef\x86\x87"
#define IC_MIC "\xef\x84\xb0"
#define IC_MICROPHONE "\xef\x84\xb0"
#define IC_FIRE "\xef\x81\xad"
#define IC_BELL "\xef\x83\xb3"
#define IC_SUN IC_CALENDAR
#define IC_PALETTE "\xef\x87\xbc"
#define IC_UPLOAD "\xef\x82\x93"
#define IC_GITHUB "\xef\x82\x9b"
#define IC_MERGE "\xef\x84\xa6"
#define IC_EXPORT "\xef\x85\x8d"
#define IC_PUZZLE "\xef\x84\xae"
#define IC_LIGHT "\xef\x86\x85"
#define IC_MOON "\xef\x86\x86"
#define IC_NONSTOP "\xf3\xb0\x9b\xa4"
#define IC_SAVE "\xef\x83\x87"
#define IC_FILTER "\xef\x82\xb0"
#define IC_COMPRESS "\xef\x81\xa6"
#define IC_CHECK_SQUARE "\xef\x81\x86"
#define IC_SQUARE_O "\xef\x82\x96"
#define IC_TRASH_O "\xef\x80\x94"
#define IC_KEYBOARD "\xef\x84\x9c"
#define IC_STETHOSCOPE "\xef\x83\xb1"
#define IC_ARROW_DOWN "\xef\x81\xa3"
#define IC_CLOUD "\xef\x83\x82"
#define IC_WRENCH "\xef\x82\xad"
#define IC_COLUMNS "\xef\x83\x9b"
#define IC_EXPAND "\xef\x81\xa5"
#define IC_PHONE "\xf3\xb0\x84\x9c"
#define IC_ROBOT "\xf3\xb0\x9a\xa9"
#define IC_SPARKLE "\xf3\xb0\x99\xb4"
