#include "imgui_internal.h"
#include "markdown.h"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "highlight.h"
#include "images.h"
#include "implot.h"
#include "mathtex.h"
#include "md4c.h"
#include "theme.h"
#include "plat.h"
#include "util.h"

using namespace theme;

namespace md {
Hooks hooks;
static int g_gen = 0;
void invalidate_all() { g_gen++; }

enum : uint8_t { ST_BOLD = 1, ST_ITAL = 2, ST_STRIKE = 4, ST_CODE = 8, ST_MATH = 16, ST_DMATH = 32 };

struct Inl {
  std::string text;
  uint8_t st = 0;
  int link = -1;
  bool br = false;
};

enum class BK { Para, Head, Code, List, Item, Quote, Table, HR, Html };

struct Block {
  BK k = BK::Para;
  int level = 0;
  std::vector<Inl> in;
  std::string lang, code;
  std::vector<Block> kids;
  bool ordered = false;
  unsigned start = 1;
  int task = 0;
  std::vector<std::vector<std::vector<Inl>>> rows;
  int head_rows = 0;
  std::vector<int> align;
};

struct Parser {
  Block root;
  std::vector<Block*> stack;
  std::vector<std::string>* links;
  std::vector<Inl>* cur = nullptr;
  uint8_t st = 0;
  std::vector<int> link_stack;
  bool in_code = false, in_html = false, in_math = false, in_head = false;

  Block* top() { return stack.back(); }

  std::vector<Inl>* target() {
    if (cur) return cur;
    Block* t = top();
    if (t->k == BK::Item || t->k == BK::Quote || t->k == BK::List) {
      Block p;
      p.k = BK::Para;
      t->kids.push_back(std::move(p));
      cur = &t->kids.back().in;
      return cur;
    }
    if (t->k == BK::Para || t->k == BK::Head) {
      cur = &t->in;
      return cur;
    }
    return nullptr;
  }

  void add_text(const char* s, size_t n, uint8_t extra = 0) {
    auto* v = target();
    if (!v) return;
    uint8_t style = st | extra;
    int link = link_stack.empty() ? -1 : link_stack.back();
    if (in_math) {
      if (!v->empty() && (v->back().st & (ST_MATH | ST_DMATH))) v->back().text.append(s, n);
      return;
    }
    if (!v->empty() && !v->back().br && v->back().st == style && v->back().link == link)
      v->back().text.append(s, n);
    else
      v->push_back(Inl{std::string(s, n), style, link});
  }
};

static std::string attr(const MD_ATTRIBUTE& a) { return a.text ? std::string(a.text, a.size) : ""; }

static int enter_block(MD_BLOCKTYPE type, void* detail, void* ud) {
  auto* p = (Parser*)ud;
  if (type == MD_BLOCK_DOC) return 0;
  Block b;
  bool push = true;
  switch (type) {
    case MD_BLOCK_QUOTE: b.k = BK::Quote; break;
    case MD_BLOCK_UL: b.k = BK::List; break;
    case MD_BLOCK_OL:
      b.k = BK::List;
      b.ordered = true;
      b.start = ((MD_BLOCK_OL_DETAIL*)detail)->start;
      break;
    case MD_BLOCK_LI: {
      auto* d = (MD_BLOCK_LI_DETAIL*)detail;
      b.k = BK::Item;
      b.task = d->is_task ? (d->task_mark == ' ' ? 1 : 2) : 0;
      break;
    }
    case MD_BLOCK_HR:
      b.k = BK::HR;
      push = false;
      break;
    case MD_BLOCK_H:
      b.k = BK::Head;
      b.level = (int)((MD_BLOCK_H_DETAIL*)detail)->level;
      break;
    case MD_BLOCK_CODE:
      b.k = BK::Code;
      b.lang = util::lower(attr(((MD_BLOCK_CODE_DETAIL*)detail)->lang));
      p->in_code = true;
      break;
    case MD_BLOCK_HTML:
      b.k = BK::Html;
      p->in_html = true;
      break;
    case MD_BLOCK_P: b.k = BK::Para; break;
    case MD_BLOCK_TABLE: b.k = BK::Table; break;
    case MD_BLOCK_THEAD:
      p->in_head = true;
      return 0;
    case MD_BLOCK_TBODY:
      p->in_head = false;
      return 0;
    case MD_BLOCK_TR: {
      Block* t = p->top();
      t->rows.emplace_back();
      if (p->in_head) t->head_rows++;
      return 0;
    }
    case MD_BLOCK_TH:
    case MD_BLOCK_TD: {
      Block* t = p->top();
      if (t->rows.empty()) t->rows.emplace_back();
      t->rows.back().emplace_back();
      if (t->rows.size() == 1) {
        auto al = ((MD_BLOCK_TD_DETAIL*)detail)->align;
        t->align.push_back(al == MD_ALIGN_CENTER ? 1 : al == MD_ALIGN_RIGHT ? 2 : 0);
      }
      p->cur = &t->rows.back().back();
      return 0;
    }
    default: return 0;
  }
  p->cur = nullptr;
  p->top()->kids.push_back(std::move(b));
  if (push) p->stack.push_back(&p->top()->kids.back());
  return 0;
}

static int leave_block(MD_BLOCKTYPE type, void*, void* ud) {
  auto* p = (Parser*)ud;
  switch (type) {
    case MD_BLOCK_QUOTE: case MD_BLOCK_UL: case MD_BLOCK_OL: case MD_BLOCK_LI: case MD_BLOCK_H:
    case MD_BLOCK_CODE: case MD_BLOCK_HTML: case MD_BLOCK_P: case MD_BLOCK_TABLE:
      if (p->stack.size() > 1) p->stack.pop_back();
      p->cur = nullptr;
      p->in_code = p->in_html = false;
      break;
    case MD_BLOCK_TH: case MD_BLOCK_TD: p->cur = nullptr; break;
    default: break;
  }
  return 0;
}

static int enter_span(MD_SPANTYPE type, void* detail, void* ud) {
  auto* p = (Parser*)ud;
  switch (type) {
    case MD_SPAN_EM: p->st |= ST_ITAL; break;
    case MD_SPAN_STRONG: p->st |= ST_BOLD; break;
    case MD_SPAN_DEL: p->st |= ST_STRIKE; break;
    case MD_SPAN_CODE: p->st |= ST_CODE; break;
    case MD_SPAN_A:
      p->links->push_back(attr(((MD_SPAN_A_DETAIL*)detail)->href));
      p->link_stack.push_back((int)p->links->size() - 1);
      break;
    case MD_SPAN_IMG:
      p->links->push_back(attr(((MD_SPAN_IMG_DETAIL*)detail)->src));
      p->link_stack.push_back((int)p->links->size() - 1);
      p->add_text(IC_IMAGE " ", strlen(IC_IMAGE " "));
      break;
    case MD_SPAN_LATEXMATH:
    case MD_SPAN_LATEXMATH_DISPLAY: {
      auto* v = p->target();
      if (v) v->push_back(Inl{"", (uint8_t)(type == MD_SPAN_LATEXMATH ? ST_MATH : ST_DMATH), -1});
      p->in_math = true;
      break;
    }
    default: break;
  }
  return 0;
}

static int leave_span(MD_SPANTYPE type, void*, void* ud) {
  auto* p = (Parser*)ud;
  switch (type) {
    case MD_SPAN_EM: p->st &= ~ST_ITAL; break;
    case MD_SPAN_STRONG: p->st &= ~ST_BOLD; break;
    case MD_SPAN_DEL: p->st &= ~ST_STRIKE; break;
    case MD_SPAN_CODE: p->st &= ~ST_CODE; break;
    case MD_SPAN_A:
    case MD_SPAN_IMG:
      if (!p->link_stack.empty()) p->link_stack.pop_back();
      break;
    case MD_SPAN_LATEXMATH:
    case MD_SPAN_LATEXMATH_DISPLAY: p->in_math = false; break;
    default: break;
  }
  return 0;
}

static int on_text(MD_TEXTTYPE type, const MD_CHAR* text, MD_SIZE size, void* ud) {
  auto* p = (Parser*)ud;
  if (p->in_code || p->in_html) {
    p->top()->code.append(text, size);
    return 0;
  }
  switch (type) {
    case MD_TEXT_BR: {
      auto* v = p->target();
      if (v) v->push_back(Inl{"", 0, -1, true});
      break;
    }
    case MD_TEXT_SOFTBR: p->add_text(" ", 1); break;
    case MD_TEXT_NULLCHAR: break;
    case MD_TEXT_ENTITY: {
      std::string e(text, size);
      static const std::pair<const char*, const char*> ents[] = {
          {"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&#39;", "'"}, {"&apos;", "'"},
          {"&nbsp;", " "}, {"&mdash;", "—"}, {"&ndash;", "–"}, {"&hellip;", "…"}, {"&times;", "×"},
          {"&rarr;", "→"}, {"&larr;", "←"}, {"&check;", "✓"}, {"&copy;", "©"}, {"&deg;", "°"}};
      for (auto& [k, v] : ents)
        if (e == k) {
          p->add_text(v, strlen(v));
          return 0;
        }
      p->add_text(text, size);
      break;
    }
    default: p->add_text(text, size); break;
  }
  return 0;
}

// md4c only knows dollars
static std::string preprocess(const std::string& s) {
  std::string out;
  out.reserve(s.size() + 16);
  bool fence = false;
  size_t i = 0;
  while (i < s.size()) {
    size_t eol = s.find('\n', i);
    if (eol == std::string::npos) eol = s.size();
    std::string_view line(s.data() + i, eol - i);
    std::string_view t = line;
    while (!t.empty() && (t[0] == ' ' || t[0] == '\t')) t.remove_prefix(1);
    if (t.starts_with("```") || t.starts_with("~~~")) fence = !fence;
    if (fence || t.starts_with("```")) {
      out.append(line);
    } else {
      bool tick = false;
      for (size_t k = 0; k < line.size(); k++) {
        char c = line[k];
        if (c == '`') tick = !tick;
        if (!tick && c == '\\' && k + 1 < line.size()) {
          char n = line[k + 1];
          if (n == '(' || n == ')') {
            out += '$';
            k++;
            continue;
          }
          if (n == '[' || n == ']') {
            out += "$$";
            k++;
            continue;
          }
        }
        out += c;
      }
    }
    if (eol < s.size()) out += '\n';
    i = eol + 1;
  }
  return out;
}

struct Frag {
  float x = 0, y = 0, w = 0, h = 0;
  ImFont* font = nullptr;
  float size = 0;
  ImU32 col = 0;
  std::string text;
  const Tex* tex = nullptr;
  int link = -1;
  uint8_t st = 0;
  float asc = 0, desc = 0;
  float ly = 0, lh = 0;
  bool brk = false;
};

struct Para {
  std::vector<Frag> frags;
  float h = 0, max_w = 0;
  bool pending = false;
};

struct CodeLay {
  std::vector<std::vector<TokSpan>> spans;
  std::vector<std::string_view> lines;
  int version = -1;
};

struct TableLay {
  std::vector<float> col_w;
  std::vector<float> row_h;
  std::vector<std::vector<Para>> cells;
  float h = 0;
};

struct Cache {
  int version = -2;
  std::string src;
  Block root;
  std::vector<std::string> links;
  float width = -1;
  int gen = -1;
  int look = -1;
  bool pending = false;
  float fit = -1, fit_max = 0, fit_size = 0;  // fit_width()'s last answer
  int fit_gen = -1, fit_look = -1;
  std::unordered_map<const void*, Para> paras;
  std::unordered_map<const void*, CodeLay> codes;
  std::unordered_map<const void*, TableLay> tables;
  std::unordered_map<const void*, json> charts;
  std::unordered_map<const void*, bool> open;
  std::unordered_map<const void*, std::vector<Inl>> wraps;
};

struct Ctx {
  Cache* c;
  ImDrawList* dl;
  float size;
  ImU32 col;
  bool compact;
  ImVec2 clip_min, clip_max;
  bool hovered;
  std::string indent = {};
  float pick_x0 = -1e9f, pick_x1 = 1e9f;
};

static float baked_ascent(ImFont* f, float size) { return f->GetFontBaked(size)->Ascent; }
static float baked_descent(ImFont* f, float size) { return -f->GetFontBaked(size)->Descent; }

static float text_w(ImFont* f, float size, std::string_view s) {
  return f->CalcTextSizeA(size, FLT_MAX, 0, s.data(), s.data() + s.size()).x;
}

static ImU32 tok_color(Tok k) {
  switch (k) {
    case Tok::Keyword: return syntax[0];
    case Tok::Type: return syntax[1];
    case Tok::String: return syntax[2];
    case Tok::Number: return syntax[3];
    case Tok::Comment: return syntax[4];
    case Tok::Func: return syntax[5];
    case Tok::Punct: return syntax[6];
    case Tok::Meta: return syntax[7];
    case Tok::Added: return syntax[8];
    case Tok::Removed: return syntax[9];
    default: return syntax[10];
  }
}

static void layout_inlines(const std::vector<Inl>& in, float width, float size, ImU32 col, ImFont* base, ImFont* boldf,
                           Para& out, bool center = false) {
  out = Para{};
  struct Line {
    std::vector<Frag> f;
    float w = 0;
    bool center = false;
    bool hard = false;
  };
  std::vector<Line> lines(1);
  float x = 0;
  const float pad = size * 0.28f;

  auto newline = [&](bool hard = false) {
    lines.back().w = x;
    lines.emplace_back();
    lines.back().hard = hard;
    x = 0;
  };
  auto place = [&](Frag fr) {
    auto& L = lines.back().f;
    if (!L.empty() && !fr.tex && !L.back().tex && L.back().font == fr.font && L.back().size == fr.size &&
        L.back().col == fr.col && L.back().link == fr.link && L.back().st == fr.st && !(fr.st & ST_CODE) &&
        std::fabs(L.back().x + L.back().w - fr.x) < 0.5f) {
      L.back().text += fr.text;
      L.back().w += fr.w;
      return;
    }
    L.push_back(std::move(fr));
  };

  for (auto& i : in) {
    if (i.br) {
      newline(true);
      continue;
    }
    if (i.st & (ST_MATH | ST_DMATH)) {
      bool display = i.st & ST_DMATH;
      std::string tex = util::trim(i.text);
      const Tex* t = mathtex::get(tex, display, size * (display ? 1.12f : 1.0f), col);
      Frag f;
      f.st = i.st;
      f.text = (display ? "$$" : "$") + tex + (display ? "$$" : "$");
      if (!t) {
        out.pending = true;
        f.w = std::min(width, (float)tex.size() * size * 0.45f);
        f.h = size;
        f.asc = size * 0.8f;
        f.desc = size * 0.2f;
      } else if (t->failed) {
        f.font = F.mono;
        f.size = size * 0.9f;
        f.col = bad;
        f.w = std::min(width, text_w(f.font, f.size, f.text));
        f.h = f.size;
        f.asc = baked_ascent(f.font, f.size);
        f.desc = baked_descent(f.font, f.size);
      } else {
        f.tex = t;
        float s = t->w > width ? width / t->w : 1.0f;
        f.w = t->w * s;
        f.h = t->h * s;
        f.desc = t->descent * s;
        f.asc = f.h - f.desc;
      }
      if (display) {
        if (x > 0) newline(true);
        f.x = 0;
        place(f);
        lines.back().center = true;
        x = f.w;
        newline(true);
      } else {
        if (x > 0 && x + f.w > width) newline();
        f.x = x;
        x += f.w;
        place(f);
      }
      continue;
    }
    ImFont* font = (i.st & ST_CODE) ? F.mono : (i.st & ST_BOLD) ? boldf : base;
    float fs = (i.st & ST_CODE) ? size * 0.88f : size;
    ImU32 c = col;
    if (i.link >= 0) c = theme::link;
    else if (i.st & ST_CODE) c = code_text;
    else if (i.st & ST_ITAL) c = is_light ? mix(col, accent, 0.12f) : mix(col, mix(accent, IM_COL32_WHITE, 0.8f), 0.25f);
    float asc = baked_ascent(font, fs), desc = baked_descent(font, fs);
    bool code = i.st & ST_CODE;
    float extra = code ? pad * 2 : 0;

    std::string_view s = i.text;
    size_t p = 0;
    bool first_piece = true;
    while (p < s.size()) {
      size_t e = p;
      while (e < s.size() && s[e] != ' ') e++;
      size_t sp = e;
      while (sp < s.size() && s[sp] == ' ') sp++;
      std::string_view word = s.substr(p, e - p), with_space = s.substr(p, sp - p);
      float ww = text_w(font, fs, word), ws = text_w(font, fs, with_space);
      float add_extra = (code && first_piece) ? pad : 0;
      if (x > 0 && x + ww + add_extra + (code && sp >= s.size() ? pad : 0) > width) {
        newline();
      }
      if (ww + extra > width) {
        size_t q = 0;
        while (q < word.size()) {
          size_t n = 0;
          float acc = 0;
          while (q + n < word.size()) {
            size_t clen = 1;
            unsigned char ch = (unsigned char)word[q + n];
            if (ch >= 0xF0) clen = 4;
            else if (ch >= 0xE0) clen = 3;
            else if (ch >= 0xC0) clen = 2;
            float cw = text_w(font, fs, word.substr(q + n, clen));
            if (x + acc + cw > width && (n > 0 || x > 0)) break;
            acc += cw;
            n += clen;
          }
          if (n == 0) {
            newline();
            continue;
          }
          Frag f{x, 0, acc, fs, font, fs, c, std::string(word.substr(q, n)), nullptr, i.link, i.st, asc, desc};
          place(f);
          x += acc;
          q += n;
          if (q < word.size()) newline();
        }
        if (sp > e) {
          Frag f{x, 0, ws - ww, fs, font, fs, c, std::string(s.substr(e, sp - e)), nullptr, i.link, i.st, asc, desc};
          place(f);
          x += ws - ww;
        }
      } else {
        Frag f{x + add_extra, 0, ws, fs, font, fs, c, std::string(with_space), nullptr, i.link, i.st, asc, desc};
        if (code) f.x = x + (first_piece ? pad : 0);
        place(f);
        x = f.x + ws + ((code && sp >= s.size()) ? pad : 0);
      }
      first_piece = false;
      p = sp;
    }
  }
  lines.back().w = x;

  float y = 0;
  float min_line = size * (1.0f + 0.5f);
  for (auto& L : lines) {
    float asc = size * 0.95f, desc = size * 0.25f;
    for (auto& f : L.f) {
      asc = std::max(asc, f.asc);
      desc = std::max(desc, f.desc);
    }
    float lh = std::max(min_line, asc + desc + size * 0.4f);
    float baseline = y + (lh - (asc + desc)) * 0.5f + asc;
    float shift = (center || L.center) ? std::max(0.0f, (width - L.w) * 0.5f) : 0;
    for (auto& f : L.f) {
      f.ly = y, f.lh = lh;
      f.brk = L.hard && &f == &L.f.front();
      f.x += shift;
      if (f.tex || (f.st & (ST_MATH | ST_DMATH)) && !f.font) f.y = baseline - (f.h - f.desc);
      else f.y = baseline - baked_ascent(f.font, f.size);
      out.frags.push_back(f);
    }
    out.max_w = std::max(out.max_w, L.w);
    y += lh;
  }
  out.h = y;
  if (lines.size() == 1 && lines[0].f.empty()) out.h = 0;
}

static struct {
  std::string q;
  int item = -1;
  std::vector<FindHit> hits;
} g_find;
void find_set(const std::string& q) { g_find.q = q, g_find.hits.clear(), g_find.item = -1; }
void find_item(int item) { g_find.item = item; }
const std::vector<FindHit>& find_hits() { return g_find.hits; }
size_t find_in(const std::string& hay, const std::string& q, size_t from) {
  if (q.empty() || hay.size() < q.size()) return std::string::npos;
  for (size_t i = from; i + q.size() <= hay.size(); i++) {
    size_t k = 0;
    while (k < q.size() && std::tolower((unsigned char)hay[i + k]) == std::tolower((unsigned char)q[k])) k++;
    if (k == q.size()) return i;
  }
  return std::string::npos;
}

// doc coords = screen + scroll, so a selection survives scrolling
struct SelEnd {
  ImVec2 p;
  int item = -1;  // keeps its text when things above it change height
  float top = 0;
  bool held = false;
};
static struct {
  ImGuiID win = 0;
  bool dragging = false, has = false, in_win = false;
  SelEnd a, b;
  float scroll = 0;
  ImVec2 click;
  int mode = 0;
  bool copy = false;
  std::string text;
  int gap = 0;
  int tabs = 0;
  std::string mark;
  size_t base = 0;
  bool mark_in = false;
} g_sel;

static bool sel_here() { return g_sel.has && g_sel.in_win && ImGui::GetCurrentWindow()->ID == g_sel.win; }

void sel_begin() {
  ImGuiWindow* w = ImGui::GetCurrentWindow();
  g_sel.in_win = true;
  g_sel.scroll = ImGui::GetScrollY();
  ImVec2 m = ImGui::GetIO().MousePos;
  ImVec2 dm(m.x, m.y + g_sel.scroll);
  bool over = ImGui::IsWindowHovered() && !ImGui::IsAnyItemHovered();
  if (ImGui::IsMouseClicked(0)) {
    if (over) {
      g_sel.win = w->ID, g_sel.has = false, g_sel.a = g_sel.b = SelEnd{dm};
      int clicks = ImGui::GetIO().MouseClickedCount[0];
      g_sel.mode = clicks >= 3 ? 2 : clicks == 2 ? 1 : 0;
      g_sel.dragging = g_sel.mode == 0;
      g_sel.click = dm;
      ImGui::ClearActiveID();  // take focus off the message box so Ctrl+C copies this selection
    }
  }
  if (g_sel.dragging && g_sel.win == w->ID) {
    if (ImGui::IsMouseDown(0)) {
      g_sel.b = SelEnd{dm};
      if (std::abs(g_sel.b.p.x - g_sel.a.p.x) + std::abs(g_sel.b.p.y - g_sel.a.p.y) > 4) g_sel.has = true;
      float past = m.y - std::clamp(m.y, w->InnerRect.Min.y, w->InnerRect.Max.y);
      if (past != 0) ImGui::SetScrollY(std::max(0.0f, g_sel.scroll + past * 30 * std::min(ImGui::GetIO().DeltaTime, 0.1f)));
      if (g_sel.has) ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
    } else {
      g_sel.dragging = false;
    }
  }
  bool typing = ImGui::GetActiveID() != 0 && ImGui::GetIO().WantTextInput;
  g_sel.copy = g_sel.has && g_sel.win == w->ID && !typing && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_C, false);
  if (g_sel.copy) g_sel.text.clear(), g_sel.gap = g_sel.tabs = 0, g_sel.mark.clear();
}

bool sel_any() { return g_sel.has; }
bool sel_dragging() { return g_sel.dragging && sel_here(); }

void sel_item(int i, float screen_top) {
  if (!g_sel.in_win || ImGui::GetCurrentWindow()->ID != g_sel.win) return;
  float top = screen_top + g_sel.scroll;
  for (SelEnd* e : {&g_sel.a, &g_sel.b}) {
    if (!e->held) {
      if (top <= e->p.y) e->item = i, e->top = top;
    } else if (e->item == i) {
      e->p.y += top - e->top;
      e->top = top;
    }
  }
}

bool sel_needs(float screen_y, float h) {
  if (!sel_here() || (h >= 0 && !g_sel.copy)) return false;
  float y = screen_y + g_sel.scroll, ay = g_sel.a.p.y, by = g_sel.b.p.y;
  return y + std::max(h, 0.0f) >= std::min(ay, by) && y <= std::max(ay, by);
}

// while collecting a selection, nothing in it counts as out of view
static void sel_unclip(ImVec2& lo, ImVec2& hi) {
  if (g_sel.copy && sel_here()) lo.y = -1e9f, hi.y = 1e9f;
}

void sel_end() {
  g_sel.in_win = false;
  if (ImGui::GetCurrentWindow()->ID != g_sel.win) return;
  g_sel.mode = 0;
  for (SelEnd* e : {&g_sel.a, &g_sel.b}) e->held = e->item >= 0;
  if (g_sel.copy) {
    while (!g_sel.text.empty() && (g_sel.text.back() == '\n' || g_sel.text.back() == ' ')) g_sel.text.pop_back();
    if (!g_sel.text.empty()) ImGui::SetClipboardText(g_sel.text.c_str());
    g_sel.copy = false;
  }
  if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) g_sel.has = false;
}

static void sel_gap(int g) { g_sel.gap = std::max(g_sel.gap, g); }

static size_t lead_spaces(const std::string& s) { return std::min(s.find_first_not_of(' '), s.size()); }

static void sel_newline(const std::string& indent) {
  auto& t = g_sel.text;
  while (!t.empty() && t.back() == ' ') t.pop_back();
  t += '\n';
  t += indent.substr(std::min(g_sel.base, lead_spaces(indent)));
}

static void sel_add(std::string_view piece, const Ctx& cx) {
  if (piece.empty()) return;
  auto& t = g_sel.text;
  bool first = t.empty();
  if (first) {
    g_sel.base = lead_spaces(g_sel.mark.empty() ? cx.indent : g_sel.mark);
    if (g_sel.mark_in) t = g_sel.mark.substr(std::min(g_sel.base, g_sel.mark.size()));
  } else {
    if (g_sel.gap >= 3) sel_newline("");
    if (g_sel.gap) sel_newline(g_sel.mark.empty() ? cx.indent : g_sel.mark);
    t.append((size_t)g_sel.tabs, '\t');
  }
  g_sel.gap = g_sel.tabs = 0;
  g_sel.mark.clear();
  t += piece;
}

template <class At>
static bool sel_part(float y, float h, size_t n, At at, size_t& c0, size_t& c1) {
  ImVec2 s = g_sel.a.p, e = g_sel.b.p;
  if (s.y > e.y) std::swap(s, e);
  if (e.y < y || s.y >= y + h) return false;
  bool s_here = s.y >= y, e_here = e.y < y + h;
  if (s_here && e_here && s.x > e.x) std::swap(s, e);
  c0 = s_here ? at(s.x) : 0;
  c1 = e_here ? at(e.x) : n;
  return c1 > c0;
}

static float text_to(const Frag& f, size_t n) { return f.font->CalcTextSizeA(f.size, FLT_MAX, 0, f.text.data(), f.text.data() + n).x; }

static bool sel_frag(const Frag& f, float x, float y, size_t& c0, size_t& c1) {
  size_t n = f.text.size();
  return sel_part(y, f.lh, n, [&](float px) -> size_t {
    if (px <= x) return 0;
    if (px >= x + f.w) return n;
    if (f.tex || !f.font) return px < x + f.w * 0.5f ? 0 : n;
    for (size_t i = 0; i < n;) {
      size_t j = i + 1;
      while (j < n && (f.text[j] & 0xC0) == 0x80) j++;
      float x0 = x + text_to(f, i), x1 = x + text_to(f, j);
      if (x1 > px) return px - x0 < x1 - px ? i : j;
      i = j;
    }
    return n;
  }, c0, c1);
}

static void word_at(std::string_view t, size_t hit, size_t& b0, size_t& b1) {
  auto word = [](char ch) { return std::isalnum((unsigned char)ch) || ch == '_' || (unsigned char)ch >= 0x80; };
  b0 = b1 = hit;
  if (hit >= t.size()) return;
  if (!word(t[hit])) {
    b1 = hit + 1;
    return;
  }
  while (b0 > 0 && word(t[b0 - 1])) b0--;
  while (b1 < t.size() && word(t[b1])) b1++;
}

static void sel_pick(ImVec2 a, ImVec2 b) {
  a.y += g_sel.scroll, b.y += g_sel.scroll;
  g_sel.a.p = a, g_sel.b.p = b;
  g_sel.has = true, g_sel.mode = 0;
}

static void draw_para(const Para& p, ImVec2 o, Ctx& cx) {
  if (o.y > cx.clip_max.y || o.y + p.h < cx.clip_min.y) return;
  if (g_sel.mode && g_sel.in_win && ImGui::GetCurrentWindow()->ID == g_sel.win) {
    ImVec2 c(g_sel.click.x, g_sel.click.y - g_sel.scroll);
    if (c.y >= o.y && c.y < o.y + p.h && c.x >= cx.pick_x0 && c.x < cx.pick_x1) {
      if (g_sel.mode == 2) {
        sel_pick(ImVec2(o.x - 1, o.y), ImVec2(std::min(cx.pick_x1, o.x + 1e6f), o.y + p.h - 1));
      } else {
        for (auto& f : p.frags) {
          float x = o.x + f.x;
          if (c.x < x || c.x >= x + f.w || c.y < o.y + f.ly || c.y >= o.y + f.ly + f.lh) continue;
          float x0 = x, x1 = x + f.w;
          if (f.font && !f.tex) {
            size_t hit = 0, b0, b1;
            while (hit + 1 < f.text.size() && x + text_to(f, hit + 1) <= c.x) hit++;
            word_at(f.text, hit, b0, b1);
            x0 = x + text_to(f, b0), x1 = x + text_to(f, b1);
          }
          float my = o.y + f.ly + f.lh * 0.5f;
          sel_pick(ImVec2(x0, my), ImVec2(x1, my));
          break;
        }
      }
    }
  }
  const bool sel = sel_here();
  ImVec2 mouse = ImGui::GetIO().MousePos;
  const float pad = cx.size * 0.28f;
  for (auto& f : p.frags) {
    ImVec2 a(o.x + f.x, o.y + f.y);
    size_t c0 = 0, c1 = 0;
    bool picked = sel && sel_frag(f, a.x, o.y + f.ly + g_sel.scroll, c0, c1);
    if (sel && g_sel.copy) {
      if (f.ly > 0) g_sel.mark.clear();
      if (f.brk) sel_gap(2);
      if (picked) sel_add(std::string_view(f.text).substr(c0, c1 - c0), cx);
    }
    if (picked && (f.tex || !f.font)) cx.dl->AddRectFilled(a, ImVec2(a.x + f.w, a.y + f.h), sel_text, S(2));
    if (f.tex) {
      cx.dl->AddImage((ImTextureID)f.tex->imid(), a, ImVec2(a.x + f.w, a.y + f.h));
      continue;
    }
    if (!f.font) {
      cx.dl->AddRectFilled(a, ImVec2(a.x + f.w, a.y + f.h), alpha(text, 0.06f), S(4));
      continue;
    }
    if (f.st & ST_CODE) {
      std::string_view t = f.text;
      float tw = text_w(f.font, f.size, util::trim(t));
      cx.dl->AddRectFilled(ImVec2(a.x - pad, a.y - f.size * 0.08f), ImVec2(a.x + tw + pad, a.y + f.size * 1.18f),
                           alpha(text, 0.07f), S(4));
    }
    if (picked)
      cx.dl->AddRectFilled(ImVec2(a.x + text_to(f, c0), a.y - f.size * 0.1f), ImVec2(a.x + text_to(f, c1), a.y + f.size * 1.15f), sel_text, S(2));
    if (!g_find.q.empty() && g_find.item >= 0)
      for (size_t at = find_in(f.text, g_find.q, 0); at != std::string::npos; at = find_in(f.text, g_find.q, at + g_find.q.size())) {
        float x0 = f.font->CalcTextSizeA(f.size, FLT_MAX, 0, f.text.data(), f.text.data() + at).x;
        float x1 = f.font->CalcTextSizeA(f.size, FLT_MAX, 0, f.text.data(), f.text.data() + at + g_find.q.size()).x;
        ImVec2 h0(a.x + x0, a.y - f.size * 0.08f), h1(a.x + x1, a.y + f.size * 1.15f);
        cx.dl->AddRectFilled(h0, h1, alpha(warn, 0.25f), S(2));
        g_find.hits.push_back({g_find.item, h0, h1});
      }
    cx.dl->AddText(f.font, f.size, a, f.col, f.text.data(), f.text.data() + f.text.size());
    if (f.st & ST_STRIKE)
      cx.dl->AddLine(ImVec2(a.x, a.y + f.size * 0.55f), ImVec2(a.x + f.w, a.y + f.size * 0.55f), f.col, S(1));
    if (f.link >= 0) {
      bool hov = cx.hovered && mouse.x >= a.x && mouse.x < a.x + f.w && mouse.y >= a.y && mouse.y < a.y + f.size * 1.2f;
      if (hov) {
        cx.dl->AddLine(ImVec2(a.x, a.y + f.size * 1.08f), ImVec2(a.x + f.w, a.y + f.size * 1.08f), f.col, S(1));
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        const std::string& url = cx.c->links[(size_t)f.link];
        ImGui::SetTooltip("%s", url.c_str());
        if (ImGui::IsMouseClicked(0)) {
          if (hooks.open_link) {
            hooks.open_link(url);
          } else if (plat::is_abs(url) || url.starts_with("file://")) {
            if (hooks.open_path) hooks.open_path(plat::norm(plat::from_file_url(url)));
          } else if (size_t c = url.find(':'); hooks.open_path && !url.starts_with("#") && (c == std::string::npos || url.find('/') < c || url.find('.') < c)) {
            hooks.open_path(url);
          } else {
            util::open_url(url);
          }
        }
      }
    }
  }
}

static Para& para_for(const void* key, const std::vector<Inl>& in, float w, float size, ImU32 col, ImFont* base,
                      ImFont* bold, Ctx& cx, bool center = false) {
  auto it = cx.c->paras.find(key);
  if (it != cx.c->paras.end()) return it->second;
  Para& p = cx.c->paras[key];
  layout_inlines(in, w, size, col, base, bold, p, center);
  if (p.pending) cx.c->pending = true;
  return p;
}

static bool small_icon_button(const char* id, const char* label, ImVec2 pos, float size) {
  ImGui::SetCursorScreenPos(pos);
  ImGui::PushFont(F.ui, size);
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(7), S(3)));
  ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_Text, dim);
  ImGui::PushID(id);
  bool r = ImGui::SmallButton(label);
  ImGui::PopID();
  ImGui::PopStyleColor(2);
  ImGui::PopStyleVar();
  ImGui::PopFont();
  return r;
}

static float draw_code(const void* key, const std::string& code, const std::string& lang, ImVec2 o, float width,
                       Ctx& cx, bool header = true) {
  auto& cl = cx.c->codes[key];
  if (cl.lines.empty() && !code.empty()) {
    cl.spans = hl::highlight(code, lang);
    std::string_view s = code;
    size_t a = 0;
    while (a <= s.size()) {
      size_t e = s.find('\n', a);
      if (e == std::string_view::npos) e = s.size();
      cl.lines.push_back(s.substr(a, e - a));
      if (e == s.size()) break;
      a = e + 1;
    }
    while (!cl.lines.empty() && cl.lines.back().empty()) cl.lines.pop_back();
  }
  float fs = cx.size * 0.86f;
  float lh = fs * 1.5f;
  float adv = F.mono->GetFontBaked(fs)->GetCharAdvance('M');
  float pad = S(12);
  float head_h = header ? cx.size * 1.9f : 0;
  int cols = std::max(8, (int)((width - pad * 2) / adv));

  auto cp_len = [](std::string_view s) {
    int n = 0;
    for (unsigned char ch : s)
      if ((ch & 0xC0) != 0x80) n++;
    return n;
  };
  int rows = 0;
  for (auto& l : cl.lines) rows += std::max(1, (cp_len(l) + cols - 1) / cols);
  float h = head_h + pad * 0.8f * 2 + rows * lh;
  if (o.y > cx.clip_max.y || o.y + h < cx.clip_min.y) return h;

  ImVec2 b(o.x + width, o.y + h);
  cx.dl->AddRectFilled(o, b, code_bg, S(8));
  cx.dl->AddRect(o, b, alpha(border, 0.8f), S(8));
  if (header) {
    cx.dl->AddRectFilled(o, ImVec2(b.x, o.y + head_h), alpha(text, 0.035f), S(8), ImDrawFlags_RoundCornersTop);
    std::string label = lang.empty() ? "code" : lang;
    cx.dl->AddText(F.medium, cx.size * 0.8f, ImVec2(o.x + pad, o.y + (head_h - cx.size * 0.8f) * 0.5f), dim,
                   label.c_str());
    ImVec2 keep = ImGui::GetCursorScreenPos();
    char id[32];
    snprintf(id, sizeof id, "cp%p", key);
    float bw = text_w(F.ui, cx.size * 0.8f, IC_COPY " Copy") + S(16);
    static const void* copied_key = nullptr;
    static double copied_at = 0;
    bool recent = copied_key == key && ImGui::GetTime() - copied_at < 1.5;
    if (small_icon_button(id, recent ? IC_CHECK " Copied" : IC_COPY " Copy",
                          ImVec2(b.x - bw - S(6), o.y + (head_h - cx.size * 0.8f - S(6)) * 0.5f), cx.size * 0.8f)) {
      util::set_clipboard(code);
      copied_key = key;
      copied_at = ImGui::GetTime();
    }
    ImGui::SetCursorScreenPos(keep);
  }
  float y = o.y + head_h + pad * 0.8f;
  bool begun = false;
  for (size_t li = 0; li < cl.lines.size(); li++) {
    std::string_view line = cl.lines[li];
    const auto& spans = li < cl.spans.size() ? cl.spans[li] : std::vector<TokSpan>{};
    int col = 0;
    float x0 = o.x + pad;
    const size_t len = (size_t)cp_len(line);
    const int nrow = std::max(1, ((int)len + cols - 1) / cols);
    auto byte_at = [&](size_t cp) {
      size_t i = 0;
      for (; i < line.size() && cp; cp--)
        do i++;
        while (i < line.size() && (line[i] & 0xC0) == 0x80);
      return i;
    };
    if (g_sel.mode && g_sel.in_win && ImGui::GetCurrentWindow()->ID == g_sel.win) {
      ImVec2 c(g_sel.click.x, g_sel.click.y - g_sel.scroll);
      if (c.x >= o.x && c.x < b.x && c.y >= y && c.y < y + nrow * lh) {
        if (g_sel.mode == 2) {
          sel_pick(ImVec2(o.x, y), ImVec2(b.x, y + nrow * lh - 1));
        } else if (int r = (int)((c.y - y) / lh), cc = (int)std::floor((c.x - x0) / adv); cc >= 0 && cc < cols && r * cols + cc < (int)len) {
          size_t b0, b1;
          word_at(line, byte_at((size_t)(r * cols + cc)), b0, b1);
          int k0 = cp_len(line.substr(0, b0)), k1 = cp_len(line.substr(0, b1));
          sel_pick(ImVec2(x0 + (k0 % cols) * adv, y + (k0 / cols + 0.5f) * lh),
                   ImVec2(x0 + ((k1 - 1) % cols + 1) * adv, y + ((k1 - 1) / cols + 0.5f) * lh));
        }
      }
    }
    if (sel_here()) {
      size_t from = len, to = 0;
      for (int r = 0; r < nrow; r++) {
        size_t n = std::min((size_t)cols, len - (size_t)r * cols), c0 = 0, c1 = 0;
        if (!sel_part(y + r * lh + g_sel.scroll, lh, n, [&](float px) { return (size_t)std::clamp((int)std::lround((px - x0) / adv), 0, (int)n); }, c0, c1)) continue;
        cx.dl->AddRectFilled(ImVec2(x0 + c0 * adv, y + r * lh), ImVec2(x0 + c1 * adv, y + (r + 1) * lh), sel_text, S(2));
        from = std::min(from, (size_t)r * cols + c0), to = std::max(to, (size_t)r * cols + c1);
      }
      if (g_sel.copy) {
        if (li) g_sel.mark.clear();
        float top = y + g_sel.scroll, lo = std::min(g_sel.a.p.y, g_sel.b.p.y), hi = std::max(g_sel.a.p.y, g_sel.b.p.y);
        if (begun && lo < top + nrow * lh && hi >= top) sel_newline(cx.indent);
        if (to > from) {
          std::string_view piece = line.substr(byte_at(from), byte_at(to) - byte_at(from));
          if (begun) g_sel.text += piece;
          else sel_add(piece, cx), begun = true;
        }
      }
    }
    auto emit = [&](std::string_view seg, ImU32 color) {
      size_t i = 0;
      while (i < seg.size()) {
        int room = cols - col;
        size_t j = i;
        int n = 0;
        while (j < seg.size() && n < room) {
          unsigned char ch = (unsigned char)seg[j];
          j += ch >= 0xF0 ? 4 : ch >= 0xE0 ? 3 : ch >= 0xC0 ? 2 : 1;
          n++;
        }
        if (y + lh >= cx.clip_min.y && y <= cx.clip_max.y)
          cx.dl->AddText(F.mono, fs, ImVec2(x0 + col * adv, y + (lh - fs) * 0.5f), color, seg.data() + i,
                         seg.data() + std::min(j, seg.size()));
        col += n;
        i = j;
        if (col >= cols && i < seg.size()) {
          col = 0;
          y += lh;
        }
      }
    };
    if (spans.empty()) emit(line, tok_color(Tok::Plain));
    size_t last = 0;
    for (auto& sp : spans) {
      if (sp.begin > last) emit(line.substr(last, sp.begin - last), tok_color(Tok::Plain));
      emit(line.substr(sp.begin, sp.end - sp.begin), tok_color(sp.kind));
      last = sp.end;
    }
    if (!spans.empty() && last < line.size()) emit(line.substr(last), tok_color(Tok::Plain));
    y += lh;
  }
  return h;
}

static float draw_chart(const void* key, const std::string& src, ImVec2 o, float width, Ctx& cx) {
  auto it = cx.c->charts.find(key);
  if (it == cx.c->charts.end()) {
    json j;
    try {
      j = json::parse(src);
    } catch (std::exception& e) {
      j = json{{"__error", e.what()}};
    }
    it = cx.c->charts.emplace(key, j).first;
  }
  json& j = it->second;
  if (j.contains("__error")) {
    float h = draw_code(key, src, "json", o, width, cx);
    return h;
  }
  float h = j.value("height", 300.0f) * scale;
  if (o.y > cx.clip_max.y || o.y + h < cx.clip_min.y) return h;

  std::string type = j.value("type", "line");
  std::string title = j.value("title", "");
  ImGui::SetCursorScreenPos(o);
  ImGui::PushID(key);
  std::vector<double> xs;
  std::vector<std::string> labels;
  if (j.contains("x") && j["x"].is_array())
    for (size_t i = 0; i < j["x"].size(); i++) {
      auto& v = j["x"][i];
      if (v.is_number()) xs.push_back(v.get<double>());
      else {
        labels.push_back(v.is_string() ? v.get<std::string>() : v.dump());
        xs.push_back((double)i);
      }
    }
  struct Series {
    std::string name;
    std::vector<double> y;
  };
  std::vector<Series> series;
  if (j.contains("series") && j["series"].is_array())
    for (auto& s : j["series"]) {
      Series se;
      se.name = s.value("name", "");
      if (s.contains("y"))
        for (auto& v : s["y"]) se.y.push_back(v.is_number() ? v.get<double>() : NAN);
      series.push_back(std::move(se));
    }
  if (series.empty() && j.contains("y")) {
    Series se;
    for (auto& v : j["y"]) se.y.push_back(v.is_number() ? v.get<double>() : NAN);
    series.push_back(std::move(se));
  }
  size_t n = series.empty() ? 0 : series[0].y.size();
  if (xs.empty())
    for (size_t i = 0; i < n; i++) xs.push_back((double)i);

  ImPlot::PushStyleVar(ImPlotStyleVar_PlotPadding, ImVec2(S(10), S(10)));
  ImGui::PushFont(F.ui, cx.size * 0.85f);
  std::string plot_id = (title.empty() ? std::string("##chart") : title) + "##p";
  if (type == "pie") {
    if (ImPlot::BeginPlot(plot_id.c_str(), ImVec2(width, h), ImPlotFlags_Equal | ImPlotFlags_NoMouseText | ImPlotFlags_NoInputs)) {
      ImPlot::SetupAxes(nullptr, nullptr, ImPlotAxisFlags_NoDecorations, ImPlotAxisFlags_NoDecorations);
      ImPlot::SetupAxesLimits(0, 1, 0, 1);
      if (!series.empty()) {
        std::vector<const char*> lp;
        for (auto& l : labels) lp.push_back(l.c_str());
        while (lp.size() < series[0].y.size()) lp.push_back("");
        ImPlot::PlotPieChart(lp.data(), series[0].y.data(), (int)series[0].y.size(), 0.5, 0.5, 0.4, "%.1f", 90);
      }
      ImPlot::EndPlot();
    }
  } else if (ImPlot::BeginPlot(plot_id.c_str(), ImVec2(width, h), ImPlotFlags_NoMouseText)) {
    ImPlot::SetupAxes(j.value("xlabel", "").c_str(), j.value("ylabel", "").c_str(), ImPlotAxisFlags_AutoFit,
                      ImPlotAxisFlags_AutoFit);
    if (!labels.empty()) {
      std::vector<const char*> lp;
      for (auto& l : labels) lp.push_back(l.c_str());
      ImPlot::SetupAxisTicks(ImAxis_X1, xs.data(), (int)xs.size(), lp.data());
    }
    if (series.size() > 1 || !series.empty() && !series[0].name.empty())
      ImPlot::SetupLegend(ImPlotLocation_NorthWest, ImPlotLegendFlags_None);
    int si = 0;
    for (auto& s : series) {
      std::string name = s.name.empty() ? "series " + std::to_string(si + 1) : s.name;
      int cnt = (int)std::min(s.y.size(), xs.size());
      if (type == "bar") {
        double bw = 0.8 / std::max<size_t>(1, series.size());
        std::vector<double> sx(xs.begin(), xs.begin() + cnt);
        for (auto& v : sx) v += (si - (series.size() - 1) / 2.0) * bw;
        ImPlot::PlotBars(name.c_str(), sx.data(), s.y.data(), cnt, bw * 0.92, ImPlotSpec(ImPlotProp_LineWeight, 0.0f));
      } else if (type == "scatter") {
        ImPlot::PlotScatter(name.c_str(), xs.data(), s.y.data(), cnt, ImPlotSpec(ImPlotProp_Marker, ImPlotMarker_Circle, ImPlotProp_MarkerSize, S(3.5f)));
      } else if (type == "area") {
        ImPlot::PlotShaded(name.c_str(), xs.data(), s.y.data(), cnt, 0.0, ImPlotSpec(ImPlotProp_FillAlpha, 0.25f));
        ImPlot::PlotLine(name.c_str(), xs.data(), s.y.data(), cnt, ImPlotSpec(ImPlotProp_LineWeight, S(2)));
      } else {
        ImPlot::PlotLine(name.c_str(), xs.data(), s.y.data(), cnt, ImPlotSpec(ImPlotProp_LineWeight, S(2)));
      }
      si++;
    }
    ImPlot::EndPlot();
  }
  ImGui::PopFont();
  ImPlot::PopStyleVar();
  ImGui::PopID();
  return h;
}

static float draw_card(const void* key, const Block& b, ImVec2 o, float width, Ctx& cx) {
  bool& open = cx.c->open[key];
  float card_h = cx.size * 3.6f;
  float h = card_h;
  if (open) h += S(8) + draw_code((const char*)key + 1, b.code, b.lang == "mermaid" ? "" : "html",
                                  ImVec2(o.x, -1e9f), width, cx, false);
  if (o.y > cx.clip_max.y || o.y + h < cx.clip_min.y) return h;
  ImVec2 e(o.x + width, o.y + card_h);
  cx.dl->AddRectFilled(o, e, panel2, S(10));
  cx.dl->AddRect(o, e, border, S(10));
  float ic = cx.size * 2.4f;
  ImVec2 ip(o.x + S(12), o.y + (card_h - ic) * 0.5f);
  cx.dl->AddRectFilled(ip, ImVec2(ip.x + ic, ip.y + ic), accent_soft, S(8));
  const char* icon = b.lang == "mermaid" ? IC_DIAGRAM : b.lang == "svg" ? IC_IMAGE : IC_GLOBE;
  float isz = cx.size * 1.1f;
  cx.dl->AddText(F.ui, isz, ImVec2(ip.x + (ic - text_w(F.ui, isz, icon)) * 0.5f, ip.y + (ic - isz) * 0.5f), accent,
                 icon);
  std::string title = b.lang == "mermaid" ? "Diagram" : "Interactive page";
  {
    auto a = b.code.find("<title>");
    auto z = b.code.find("</title>");
    if (a != std::string::npos && z != std::string::npos && z > a) title = b.code.substr(a + 7, z - a - 7);
  }
  float tx = ip.x + ic + S(12);
  cx.dl->AddText(F.semi, cx.size, ImVec2(tx, o.y + card_h * 0.5f - cx.size * 1.1f), text, title.c_str());
  std::string sub = b.lang == "mermaid" ? "Mermaid diagram · opens in a browser window"
                                        : "HTML artifact · opens in a browser window";
  cx.dl->AddText(F.ui, cx.size * 0.82f, ImVec2(tx, o.y + card_h * 0.5f + cx.size * 0.1f), dim, sub.c_str());

  ImVec2 keep = ImGui::GetCursorScreenPos();
  ImGui::PushID(key);
  ImGui::PushFont(F.medium, cx.size * 0.85f);
  float bh = cx.size * 1.9f;
  float bw1 = text_w(F.medium, cx.size * 0.85f, IC_EXTERNAL " Open") + S(22);
  float bw2 = text_w(F.medium, cx.size * 0.85f, IC_CODE " Source") + S(22);
  ImGui::SetCursorScreenPos(ImVec2(e.x - bw1 - bw2 - S(20), o.y + (card_h - bh) * 0.5f));
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(11), (bh - cx.size * 0.85f) * 0.5f));
  if (ImGui::Button(IC_CODE " Source")) open = !open;
  ImGui::SameLine(0, S(6));
  ImGui::PushStyleColor(ImGuiCol_Button, accent);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, mix(accent, text, 0.15f));
  ImGui::PushStyleColor(ImGuiCol_Text, on_accent);
  if (ImGui::Button(IC_EXTERNAL " Open")) {
    if (b.lang == "mermaid" && hooks.open_mermaid) hooks.open_mermaid(b.code);
    else if (hooks.open_html) hooks.open_html(b.code, title);
  }
  ImGui::PopStyleColor(3);
  ImGui::PopStyleVar();
  ImGui::PopFont();
  ImGui::PopID();
  ImGui::SetCursorScreenPos(keep);
  if (open) draw_code((const char*)key + 1, b.code, b.lang == "mermaid" ? "" : "html", ImVec2(o.x, o.y + card_h + S(8)),
                      width, cx, false);
  return h;
}

static float draw_svg(const Block& b, ImVec2 o, float width, Ctx& cx) {
  const Tex* nat = images::svg(b.code, 0);
  if (!nat || nat->failed) return draw_code(&b, b.code, "xml", o, width, cx);
  float w = std::min(width, nat->w * scale);
  const Tex* t = images::svg(b.code, w);
  if (!t || t->failed) return 0;
  float h = t->h * (w / t->w);
  if (!(o.y > cx.clip_max.y || o.y + h < cx.clip_min.y))
    cx.dl->AddImage((ImTextureID)t->imid(), o, ImVec2(o.x + w, o.y + h));
  return h;
}

constexpr float kCellPad = 9, kTableText = 0.93f;
static std::vector<float> columns(const Block& b, float fs) {  // as wide as their text
  std::vector<float> w;
  for (size_t r = 0; r < b.rows.size(); r++)
    for (size_t c = 0; c < b.rows[r].size(); c++) {
      if (c >= w.size()) w.push_back(S(30));
      Para p;
      layout_inlines(b.rows[r][c], 1e9f, fs, text, (int)r < b.head_rows ? F.semi : F.ui, F.semi, p);
      w[c] = std::max(w[c], std::ceil(p.max_w + S(kCellPad) * 2) + 1);  // the extra pixel: rounding must not break a word
    }
  return w;
}

static float draw_table(const Block& b, ImVec2 o, float width, Ctx& cx) {
  auto& tl = cx.c->tables[&b];
  size_t ncol = 0;
  for (auto& r : b.rows) ncol = std::max(ncol, r.size());
  if (ncol == 0) return 0;
  float pad = S(kCellPad);
  float fs = cx.size * kTableText;
  if (tl.col_w.empty()) {
    std::vector<float> natural = columns(b, fs);
    float total = 0;
    for (float v : natural) total += v;
    tl.col_w = natural;
    if (total > width) {
      float fair = width / ncol;
      float fixed = 0, flex = 0;
      for (float v : natural) (v <= fair ? fixed : flex) += v;
      float remain = width - fixed;
      for (auto& v : tl.col_w)
        if (v > fair) v = std::max(S(60), v / flex * remain);
    }
    tl.cells.assign(b.rows.size(), {});
    tl.row_h.assign(b.rows.size(), 0);
    tl.h = 0;
    for (size_t r = 0; r < b.rows.size(); r++) {
      tl.cells[r].resize(ncol);
      float rh = fs * 1.5f;
      for (size_t c = 0; c < b.rows[r].size(); c++) {
        bool head = (int)r < b.head_rows;
        layout_inlines(b.rows[r][c], tl.col_w[c] - pad * 2, fs, head ? text : mix(text, dim, 0.2f),
                       head ? F.semi : F.ui, F.semi, tl.cells[r][c], c < b.align.size() && b.align[c] == 1);
        if (tl.cells[r][c].pending) cx.c->pending = true;
        rh = std::max(rh, tl.cells[r][c].h);
      }
      tl.row_h[r] = rh + pad;
      tl.h += tl.row_h[r];
    }
  }
  float tw = 0;
  for (float v : tl.col_w) tw += v;
  float h = tl.h;
  if (o.y > cx.clip_max.y || o.y + h < cx.clip_min.y) return h;
  ImVec2 e(o.x + tw, o.y + h);
  cx.dl->AddRectFilled(o, e, alpha(text, 0.02f), S(8));
  float y = o.y;
  for (size_t r = 0; r < tl.row_h.size(); r++) {
    if ((int)r < b.head_rows)
      cx.dl->AddRectFilled(ImVec2(o.x, y), ImVec2(e.x, y + tl.row_h[r]), alpha(text, 0.05f), r == 0 ? S(8) : 0,
                           ImDrawFlags_RoundCornersTop);
    else if (r % 2 == 0)
      cx.dl->AddRectFilled(ImVec2(o.x, y), ImVec2(e.x, y + tl.row_h[r]), alpha(text, 0.015f));
    float x = o.x;
    if (r) sel_gap(2);
    g_sel.tabs = 0;
    for (size_t c = 0; c < ncol; c++) {
      if (c) g_sel.tabs++;
      cx.pick_x0 = x, cx.pick_x1 = x + tl.col_w[c];
      auto& p = tl.cells[r][c];
      float cx0 = x + pad;
      if (c < b.align.size() && b.align[c] == 2) cx0 = x + tl.col_w[c] - pad - p.max_w;
      draw_para(p, ImVec2(cx0, y + pad * 0.5f), cx);
      x += tl.col_w[c];
    }
    y += tl.row_h[r];
    if (r + 1 < tl.row_h.size()) cx.dl->AddLine(ImVec2(o.x, y), ImVec2(e.x, y), alpha(border, 0.9f), S(1));
  }
  g_sel.tabs = 0;
  cx.pick_x0 = -1e9f, cx.pick_x1 = 1e9f;
  cx.dl->AddRect(o, e, border, S(8));
  return h;
}

constexpr float kListIndent = 1.55f;  // of the text size
constexpr float kQuotePad = 16;
static std::pair<ImFont*, float> head_font(int level, float size) {
  static const float mul[] = {1.0f, 1.55f, 1.32f, 1.16f, 1.05f, 1.0f, 1.0f};
  return {level <= 2 ? F.bold : F.semi, size * mul[std::clamp(level, 1, 6)]};
}

// The widest line of these blocks. Charts and pictures don't count: they take the room they get.
static float widest(const std::vector<Block>& kids, float width, float size) {
  float w = 0;
  for (auto& b : kids) {
    float in = b.k == BK::List ? size * kListIndent : b.k == BK::Quote ? S(kQuotePad) : 0;
    if (b.k == BK::Para || b.k == BK::Head) {
      auto [f, fs] = b.k == BK::Head ? head_font(b.level, size) : std::pair(F.ui, size);
      Para p;
      layout_inlines(b.in, width, fs, text, f, b.k == BK::Head ? F.bold : F.semi, p);
      w = std::max(w, p.max_w);
    } else if (b.k == BK::Code || b.k == BK::Html) {
      size_t n = 0;
      for (auto& l : util::split(b.code, '\n')) n = std::max(n, l.size());
      w = std::max(w, std::max(size * 13, S(26) + (float)std::min<size_t>(n, 500) * text_w(F.mono, size * 0.86f, "M")));  // its head has a name and "Copy"
    } else if (b.k == BK::Table) {
      float t = 0;
      for (float v : columns(b, size * kTableText)) t += v;
      w = std::max(w, t);
    } else if (!b.kids.empty()) w = std::max(w, in + widest(b.kids, width - in, size));
  }
  return w;
}

static float draw_blocks(const std::vector<Block>& kids, ImVec2 o, float width, Ctx& cx, int depth);

static float draw_block(const Block& b, ImVec2 o, float width, Ctx& cx, int depth) {
  float sz = cx.size;
  switch (b.k) {
    case BK::Para: {
      Para& p = para_for(&b, b.in, width, sz, cx.col, F.ui, F.semi, cx);
      draw_para(p, o, cx);
      return p.h;
    }
    case BK::Head: {
      auto [f, hs] = head_font(b.level, sz);
      float top = (cx.compact ? 0.2f : 0.45f) * sz;
      Para& p = para_for(&b, b.in, width, hs, text, f, F.bold, cx);
      draw_para(p, ImVec2(o.x, o.y + top), cx);
      float h = top + p.h;
      if (b.level <= 2 && !cx.compact) {
        cx.dl->AddLine(ImVec2(o.x, o.y + h + S(2)), ImVec2(o.x + width, o.y + h + S(2)), alpha(border, 0.8f), S(1));
        h += S(6);
      }
      return h;
    }
    case BK::Code: {
      std::string l = b.lang;
      if (l == "chart" || l == "plot" || l == "graph") return draw_chart(&b, b.code, o, width, cx);
      if (l == "math" || l == "latex" || l == "tex" || l == "katex") {
        auto& v = cx.c->wraps[&b];
        if (v.empty()) v.push_back(Inl{util::trim(b.code), ST_DMATH});
        Para& p = para_for(&b, v, width, sz, cx.col, F.ui, F.semi, cx);
        draw_para(p, o, cx);
        return p.h;
      }
      if (l == "svg") return draw_svg(b, o, width, cx);
      if (l == "html" || l == "mermaid") {
        if (l == "mermaid" || b.code.find("<html") != std::string::npos || b.code.find("<body") != std::string::npos ||
            b.code.find("<script") != std::string::npos || b.code.size() > 400)
          return draw_card(&b, b, o, width, cx);
      }
      return draw_code(&b, b.code, b.lang, o, width, cx);
    }
    case BK::Html: return draw_code(&b, b.code, "html", o, width, cx);
    case BK::HR: {
      float y = o.y + sz * 0.6f;
      cx.dl->AddLine(ImVec2(o.x, y), ImVec2(o.x + width, y), border, S(1));
      return sz * 1.2f;
    }
    case BK::Quote: {
      float pad = S(kQuotePad);
      Ctx q = cx;
      q.col = dim;
      float h = draw_blocks(b.kids, ImVec2(o.x + pad, o.y), width - pad, q, depth + 1);
      cx.dl->AddRectFilled(ImVec2(o.x + S(2), o.y), ImVec2(o.x + S(5), o.y + h), alpha(accent, 0.6f), S(2));
      return h;
    }
    case BK::List: {
      float indent = sz * kListIndent;
      float y = o.y;
      unsigned n = b.start;
      for (size_t i = 0; i < b.kids.size(); i++) {
        const Block& it = b.kids[i];
        float iy = y;
        Ctx ic = cx;
        if (g_sel.copy) {
          std::string mark = it.task ? (it.task == 2 ? "- [x] " : "- [ ] ") : b.ordered ? std::to_string(n) + ". " : "- ";
          if (i) sel_gap(2);
          g_sel.mark = cx.indent + mark;
          const SelEnd& s0 = g_sel.a.p.y <= g_sel.b.p.y ? g_sel.a : g_sel.b;
          g_sel.mark_in = s0.p.y < iy + g_sel.scroll || s0.p.x < o.x + indent - sz * 0.35f;
          ic.indent += std::string(it.task ? 2 : mark.size(), ' ');
        }
        float h = draw_blocks(it.kids, ImVec2(o.x + indent, iy), width - indent, ic, depth + 1);
        g_sel.mark.clear();
        if (!(iy > cx.clip_max.y || iy + sz * 2 < cx.clip_min.y)) {
          float base_y = iy + (sz * 1.5f - sz) * 0.5f;
          if (it.task) {
            float bx = o.x + indent - sz * 1.2f, by = base_y + sz * 0.1f, bs = sz * 0.85f;
            cx.dl->AddRect(ImVec2(bx, by), ImVec2(bx + bs, by + bs), dim, S(3), 0, S(1.5f));
            if (it.task == 2) {
              cx.dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bs, by + bs), accent, S(3));
              cx.dl->AddText(F.ui, sz * 0.7f, ImVec2(bx + bs * 0.15f, by + bs * 0.08f), on_accent,
                             IC_CHECK);
            }
          } else if (b.ordered) {
            std::string m = std::to_string(n) + ".";
            float mw = text_w(F.medium, sz, m);
            cx.dl->AddText(F.medium, sz, ImVec2(o.x + indent - mw - sz * 0.4f, base_y), dim, m.c_str());
          } else {
            float r = sz * (depth % 2 ? 0.16f : 0.19f);
            ImVec2 c(o.x + indent - sz * 0.75f, base_y + sz * 0.55f);
            if (depth % 2) cx.dl->AddCircle(c, r, dim, 0, S(1.2f));
            else cx.dl->AddCircleFilled(c, r, dim);
          }
        }
        y += h + (cx.compact ? sz * 0.1f : sz * 0.2f);
        n++;
      }
      return y - o.y;
    }
    case BK::Table: return draw_table(b, o, width, cx);
    case BK::Item: return draw_blocks(b.kids, o, width, cx, depth);
  }
  return 0;
}

static float draw_blocks(const std::vector<Block>& kids, ImVec2 o, float width, Ctx& cx, int depth) {
  float y = o.y;
  float gap = cx.compact ? cx.size * 0.35f : cx.size * 0.7f;
  for (size_t i = 0; i < kids.size(); i++) {
    float h = draw_block(kids[i], ImVec2(o.x, y), width, cx, depth);
    y += h;
    if (i + 1 < kids.size()) {
      bool list_tight = kids[i].k == BK::Para && depth > 0;
      if (g_sel.copy) {
        g_sel.mark.clear();
        sel_gap(list_tight && kids[i + 1].k == BK::List ? 2 : 3);
      }
      y += list_tight ? cx.size * 0.25f : gap;
    }
  }
  return y - o.y;
}

static Cache* parse(const std::string& src, int version, std::shared_ptr<void>& cache, bool breaks) {
  if (!cache) cache = std::make_shared<Cache>();
  Cache* c = (Cache*)cache.get();
  if (c->version != version || c->src.size() != src.size()) {
    c->version = version;
    c->src = src;
    c->root = Block{};
    c->links.clear();
    c->paras.clear();
    c->codes.clear();
    c->tables.clear();
    c->charts.clear();
    c->wraps.clear();
    c->open.clear();
    c->pending = false;
    Parser p;
    p.links = &c->links;
    p.stack.push_back(&p.root);
    MD_PARSER parser{};
    parser.flags = MD_FLAG_TABLES | MD_FLAG_STRIKETHROUGH | MD_FLAG_TASKLISTS | MD_FLAG_PERMISSIVEAUTOLINKS |
                   MD_FLAG_LATEXMATHSPANS | MD_FLAG_NOHTMLBLOCKS | MD_FLAG_NOHTMLSPANS | (breaks ? MD_FLAG_HARD_SOFT_BREAKS : 0);
    parser.enter_block = enter_block;
    parser.leave_block = leave_block;
    parser.enter_span = enter_span;
    parser.leave_span = leave_span;
    parser.text = on_text;
    std::string pre = preprocess(src);
    md_parse(pre.data(), (MD_SIZE)pre.size(), &parser, &p);
    c->root = std::move(p.root);
    c->width = c->fit = -1;
  }
  return c;
}

float fit_width(const std::string& src, int version, std::shared_ptr<void>& cache, float max, const Opts& o) {
  Cache* c = parse(src, version, cache, o.breaks);
  float size = o.size > 0 ? o.size : text_size();
  if (c->fit < 0 || c->fit_max != max || c->fit_size != size || c->fit_gen != g_gen || c->fit_look != scheme_gen) {
    c->fit_max = max, c->fit_size = size, c->fit_gen = g_gen, c->fit_look = scheme_gen;
    c->fit = std::min(max, std::ceil(widest(c->root.kids, max, size)) + 1);
  }
  return c->fit;
}

float render(const std::string& src, int version, std::shared_ptr<void>& cache, float width, const Opts& o) {
  Cache* c = parse(src, version, cache, o.breaks);
  if (std::fabs(c->width - width) > 0.5f || (c->pending && c->gen != g_gen) || c->look != scheme_gen) {
    c->look = scheme_gen;
    c->paras.clear();
    c->tables.clear();
    c->codes.clear();
    c->pending = false;
    c->width = width;
    c->gen = g_gen;
  }
  Ctx cx;
  cx.c = c;
  cx.dl = ImGui::GetWindowDrawList();
  cx.size = o.size > 0 ? o.size : text_size();
  cx.col = o.color ? o.color : text;
  cx.compact = o.compact;
  cx.clip_min = cx.dl->GetClipRectMin();
  cx.clip_max = cx.dl->GetClipRectMax();
  sel_unclip(cx.clip_min, cx.clip_max);
  cx.hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
  ImVec2 origin = ImGui::GetCursorScreenPos();
  sel_gap(3);
  float h = draw_blocks(c->root.kids, origin, width, cx, 0);
  ImGui::SetCursorScreenPos(origin);
  ImGui::Dummy(ImVec2(width, std::max(h, 1.0f)));
  return h;
}

void code_block(const std::string& code, const std::string& lang, float width, std::shared_ptr<void>& cache,
                int version, float max_height) {
  if (!cache) cache = std::make_shared<Cache>();
  Cache* c = (Cache*)cache.get();
  if (c->version != version || std::fabs(c->width - width) > 0.5f || c->look != scheme_gen) {
    c->look = scheme_gen;
    c->version = version;
    c->codes.clear();
    c->width = width;
  }
  // the layout keeps views into the text, so own a copy
  if (c->src != code) {
    c->src = code;
    c->codes.clear();
  }
  Ctx cx;
  cx.c = c;
  cx.dl = ImGui::GetWindowDrawList();
  cx.size = text_size() * 0.95f;
  cx.col = text;
  cx.compact = true;
  cx.clip_min = cx.dl->GetClipRectMin();
  cx.clip_max = cx.dl->GetClipRectMax();
  sel_unclip(cx.clip_min, cx.clip_max);
  cx.hovered = ImGui::IsWindowHovered();
  ImVec2 origin = ImGui::GetCursorScreenPos();
  sel_gap(3);
  float h = draw_code(c, c->src, lang, origin, width, cx, false);
  ImGui::SetCursorScreenPos(origin);
  ImGui::Dummy(ImVec2(width, h));
  (void)max_height;
}

}  // namespace md
