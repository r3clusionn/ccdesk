#include <algorithm>
#include <cmath>

#include "app.h"
#include "remote.h"
#include "implot.h"

using namespace theme;
void wake_ui();

// a browser profile per account, so each stays signed in
void open_as_account(const Account& a, const std::string& url) {
  std::string br = plat::browser();
  if (br.empty()) {
    util::open_url(url);
    return;
  }
  std::string dir = util::home() + "/.config/ccdesk/browser/" + (a.dir.empty() ? std::string("default") : util::basename(a.dir));
  util::mkdirs(dir);
  util::spawn_detached({br, "--user-data-dir=" + dir, "--no-first-run", "--app=" + url});
}

std::string account_initial(const std::string& name) {
  if (name.empty()) return "?";
  if (isdigit((unsigned char)name.back())) return std::string(1, name.back());
  return (unsigned char)name[0] < 0x80 ? std::string(1, (char)toupper((unsigned char)name[0])) : name.substr(0, util::utf8_len(name, 0));
}

namespace {
void limit_line(const char* label, double pct, double reset, const std::string& note = "") {
  float ts = text_size(), w = ImGui::GetContentRegionAvail().x, h = ts * 1.35f;
  ImVec2 p = ImGui::GetCursorScreenPos();
  ImGui::Dummy(ImVec2(w, h));
  auto* dl = ImGui::GetWindowDrawList();
  ui::dtext(dl, ImVec2(p.x, p.y + h * 0.5f), label, F.medium, ts * 0.84f, mix(text, dim, 0.5f));
  float lw = ui::text_w(label, F.medium, ts * 0.84f);
  if (!note.empty()) {
    bool bad = note.find("hit the limit") != std::string::npos;
    ui::dtext(dl, ImVec2(p.x + lw + S(7), p.y + h * 0.5f), IC_CHART, F.ui, ts * 0.74f, bad ? warn : faint);
    if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(p, ImVec2(p.x + lw + S(24), p.y + h))) ui::tooltip(note.c_str());
    lw += S(22);
  }
  if (reset > util::now()) {
    std::string r = "resets " + util::fmt_until(reset);
    float room = w - lw - S(10);
    if (ui::text_w(r.c_str(), F.ui, ts * 0.78f) > room) r = util::fmt_until(reset);
    float rw = ui::text_w(r.c_str(), F.ui, ts * 0.78f);
    ui::dtext(dl, ImVec2(p.x + w - rw, p.y + h * 0.5f), r.c_str(), F.ui, ts * 0.78f, dim);
    if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(ImVec2(p.x + w - rw, p.y), ImVec2(p.x + w, p.y + h))) ui::tooltip(util::fmt_date(reset, "Resets %a %b %d, %H:%M").c_str());
  }
  std::string v = pct >= 0 ? std::to_string((int)std::round(pct)) + "%" : "–";
  p = ImGui::GetCursorScreenPos();
  float nh = ts * 1.75f, nw = ui::text_w("100%", F.bold, ts * 1.45f) + S(8), cy = p.y + nh * 0.5f;
  ImU32 col = pct >= 0 ? usage_color(pct) : faint;
  ImGui::Dummy(ImVec2(w, nh));
  ui::dtext(dl, ImVec2(p.x, cy), v.c_str(), F.bold, ts * 1.45f, col);
  float bx = p.x + nw, bh = S(4);
  dl->AddRectFilled(ImVec2(bx, cy - bh), ImVec2(p.x + w, cy + bh), alpha(text, 0.09f), bh);
  if (pct > 0) dl->AddRectFilled(ImVec2(bx, cy - bh), ImVec2(bx + std::max(bh * 2, (p.x + w - bx) * (float)std::min(1.0, pct / 100)), cy + bh), col, bh);
}

void number_tile(const char* id, const char* icon, ImU32 col, const char* label, const std::string& value, const std::string& sub, float w) {
  float ts = text_size(), h = S(86);
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, S(2)));
  ui::card_begin(id, ImVec2(w, h), panel2);
  auto* dl = ImGui::GetWindowDrawList();
  ImVec2 p = ImGui::GetWindowPos();
  float t = S(34), x = p.x + S(14) + t + S(12), room = p.x + w - S(10) - x;
  ui::tile_at(dl, ImVec2(p.x + S(14), p.y + (h - t) * 0.5f), t, icon, col);
  ui::dtext(dl, ImVec2(x, p.y + h * 0.5f - ts * 1.3f), label, F.medium, ts * 0.8f, dim, room);
  ui::dtext(dl, ImVec2(x, p.y + h * 0.5f), value.c_str(), F.bold, ts * 1.45f, text, room);
  ui::dtext(dl, ImVec2(x, p.y + h * 0.5f + ts * 1.3f), sub.c_str(), F.ui, ts * 0.76f, faint, room);
  ui::card_end();
  ImGui::PopStyleVar();
}

void share_line(const char* icon, ImU32 col, const std::string& name, const std::string& value, double part) {
  float w = ImGui::GetContentRegionAvail().x;
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, S(1)));
  ui::fact(icon, col, name.c_str(), value);
  ui::bar((float)(part * 100), col, ImVec2(w, S(5)));
  ImGui::PopStyleVar();
  ImGui::Dummy(ImVec2(0, S(3)));
}

}  // namespace

void App::draw_usage(float W, float H) {
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(28), S(20)));
  ImGui::BeginChild("##usage", ImVec2(W, H), ImGuiChildFlags_AlwaysUseWindowPadding);
  ui::vscroll_only();
  float ts = text_size();
  float aw = ImGui::GetContentRegionAvail().x;

  bool any_fetch = false;
  for (auto& a : acc.list) any_fetch |= a.usage.fetching;
  auto head = [&](const char* icon, ImU32 col, const char* name, const char* tip) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    float h = ImGui::GetFrameHeight(), t = ts * 1.7f;
    auto* dl = ImGui::GetWindowDrawList();
    ui::tile_at(dl, ImVec2(p.x, p.y + (h - t) * 0.5f), t, icon, col);
    ui::dtext(dl, ImVec2(p.x + t + S(9), p.y + h * 0.5f), name, F.semi, ts * 1.05f, text);
    float nw = ui::text_w(name, F.semi, ts * 1.05f), iw = ui::info_at(dl, ImVec2(p.x + t + S(9) + nw, p.y + h * 0.5f), tip);
    ImGui::Dummy(ImVec2(t + S(9) + nw + iw, h));
    ImGui::SameLine(0, 0);
  };
  head(IC_USERS, ui::tint(0), "Your accounts", "Live plan limits for each login. Switching an open session to another account keeps its conversation.");
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(S(8), ImGui::GetContentRegionAvail().x - S(140)));
  if (ui::button(any_fetch ? IC_SPINNER "  Refreshing…" : IC_REFRESH "  Refresh all", ImVec2(S(140), 0), false, !any_fetch)) acc.poll_all();
  ImGui::Dummy(ImVec2(0, S(4)));

  TokenStats snap;
  store.tokens.snapshot(snap);
  static double looked = 0;
  if (util::now() - looked > 15) looked = util::now(), store.tokens.poke();
  std::string today = util::day_key(util::now()), month = util::month_key(util::now()), wk = util::day_key(util::now() - 6 * 86400);

  int n = (int)acc.list.size();
  float gap = S(12);
  int per = std::clamp((int)((aw + gap) / (S(190) + gap)), 1, std::max(1, n));
  float cw = (aw - gap * (per - 1)) / per;
  static float need = S(330);
  float foot = ImGui::GetFrameHeight(), card_h = need + foot + S(14) + S(10), need_now = 0;
  for (int i = 0; i < n; i++) {
    auto& a = acc.list[i];
    auto& u = a.usage;
    if (i % per) ImGui::SameLine(0, gap);
    else if (i) ImGui::Dummy(ImVec2(0, gap - 2 * ImGui::GetStyle().ItemSpacing.y));
    ImGui::PushID(i);
    ui::card_begin("acc", ImVec2(cw, card_h), panel2);
    float iw = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    auto* dl = ImGui::GetWindowDrawList();
    float av = S(34), nx = p.x + av + S(11), right = p.x + iw;
    account_tile_button(i, p, av);
    bool hide = store.cfg.value("redact", false);
    std::string sub = u.known && !u.logged_in ? "Not logged in" : !u.known && u.plan.empty() ? "Checking…" : u.plan;
    if (!u.email.empty() && !hide) sub += (sub.empty() ? "" : "  ·  ") + u.email;
    if (u.extra_usage) sub += "  ·  extra usage on";
    if (u.fetching) {
      ImGui::SetCursorScreenPos(ImVec2(right - S(14), p.y + av * 0.5f - S(7)));
      ui::spinner(S(7), dim);
      right -= S(20);
    }
    if (i == acc.active && multi()) {
      float fs = ts * 0.76f, w = ui::text_w("for new chats", F.medium, fs) + S(16), h = ts * 1.4f, cy = p.y + av * 0.5f;
      bool small = right - w - nx < S(70);
      if (small) w = h;
      ImVec2 a0(right - w, cy - h * 0.5f), a1(right, cy + h * 0.5f);
      dl->AddRectFilled(a0, a1, alpha(accent, 0.16f), h * 0.5f);
      ui::dtext(dl, ImVec2(a0.x + (small ? (h - ui::text_w(IC_CHECK, F.ui, fs)) * 0.5f : S(8)), cy), small ? IC_CHECK : "for new chats", small ? F.ui : F.medium, fs, accent);
      if (ImGui::IsMouseHoveringRect(a0, a1) && ImGui::IsWindowHovered()) ui::tooltip("New chats start on this account");
      right -= w + S(8);
    }
    static char name_buf[3][64];
    static bool editing[3] = {};
    if (editing[i]) {
      ImGui::SetCursorScreenPos(ImVec2(nx, p.y));
      ImGui::SetNextItemWidth(right - nx);
      if (ImGui::InputText("##nm", name_buf[i], 64, ImGuiInputTextFlags_EnterReturnsTrue) ||
          ImGui::IsItemDeactivated()) {
        if (strlen(name_buf[i])) a.name = name_buf[i];
        editing[i] = false;
        save_config();
      }
    } else {
      float mid = p.y + av * 0.5f;
      ui::dtext(dl, ImVec2(nx, sub.empty() ? mid : mid - ts * 0.62f), a.name.c_str(), F.semi, ts * 1.02f, text, right - nx);
      if (!sub.empty()) ui::dtext(dl, ImVec2(nx, mid + ts * 0.66f), sub.c_str(), F.ui, ts * 0.78f, dim, right - nx);
      ImGui::SetCursorScreenPos(ImVec2(nx, p.y));
      if (ImGui::InvisibleButton("rename", ImVec2(std::max(S(10), right - nx), av))) {
        snprintf(name_buf[i], 64, "%s", a.name.c_str());
        editing[i] = true;
      }
      if (ImGui::IsItemHovered()) ui::tooltip((sub + (sub.empty() ? "" : "\n") + "Click to rename").c_str());
    }
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + av));
    ImGui::Dummy(ImVec2(0, 0));
    ImGui::Dummy(ImVec2(0, S(2)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, S(2)));

    if (u.known && !u.logged_in) {
      if (ui::button(IC_SIGN_IN "  Log in", ImVec2(iw - S(30), 0), true)) acc.login(i);
      ui::info("Sign in once and CCDesk keeps this account ready. The login opens in a terminal and your browser.");
      if (!u.error.empty() && u.error != "Not logged in") ui::text(u.error.c_str(), F.ui, ts * 0.75f, faint);
    } else {
      std::string fc = forecast(i);
      if (fc.rfind("Not enough data", 0) == 0 || fc.rfind("Limit reached", 0) == 0) fc.clear();
      limit_line("5-hour window", u.five, u.five_reset, fc);
      ImGui::Dummy(ImVec2(0, S(4)));
      limit_line("Weekly", u.week, u.week_reset);
      for (auto& [k, v] : u.extra_windows)
        limit_line(k == "seven_day_opus" ? "Weekly, Opus only" : k == "seven_day_sonnet" ? "Weekly, Sonnet only" : k.c_str(), v, 0);
      ImGui::Dummy(ImVec2(0, S(9)));
      ImVec2 q = ImGui::GetCursorScreenPos();
      dl->AddLine(q, ImVec2(q.x + iw, q.y), alpha(border, 0.8f));
      ImGui::Dummy(ImVec2(0, S(8)));
      if (u.breakdown.is_object() && u.breakdown.contains("rows")) {
        const ImU32 seg[] = {accent, ui::tint(0), ui::tint(3), ui::tint(2), faint};
        int used = 0, k = 0;
        std::string only;
        for (auto& r : u.breakdown["rows"])
          if (r.value("percent", 0) > 0) used++, only = r.value("display_name", std::string("?"));
        if (used == 1) ui::fact(IC_CHART, accent, "This week went to", only);
        else if (used > 1) {
          ui::fact(IC_CHART, accent, "This week went to", "");
          ImVec2 bp = ImGui::GetCursorScreenPos();
          float bh = S(7), x = bp.x;
          dl->AddRectFilled(bp, ImVec2(bp.x + iw, bp.y + bh), alpha(text, 0.08f), bh * 0.5f);
          for (auto& r : u.breakdown["rows"]) {
            float pw = iw * std::clamp(r.value("percent", 0), 0, 100) / 100.0f;
            if (pw > 0) dl->AddRectFilled(ImVec2(x, bp.y), ImVec2(x + std::max(S(1), pw - S(1.5f)), bp.y + bh), seg[std::min(k, 4)], bh * 0.5f);
            x += pw;
            k++;
          }
          ImGui::Dummy(ImVec2(iw, bh + S(2)));
          k = 0;
          for (auto& r : u.breakdown["rows"]) {
            int pc = r.value("percent", 0), at = std::min(k++, 4);
            if (pc > 0) ui::fact("", seg[at], r.value("display_name", std::string("?")).c_str(), std::to_string(pc) + "%");
          }
        }
      }
    }
    double next = a.next_charge();
    if (next > 0) {
      int days = (int)std::ceil((next - util::now()) / 86400.0);
      std::string tip = a.billing.day_override ? "" : "Estimated from the day you subscribed; set the exact day with Billing below.";
      if (u.sub_created > 0) tip += (tip.empty() ? "" : "\n") + ("Subscribed since " + util::fmt_date(u.sub_created, "%b %d, %Y"));
      if (!a.billing.note.empty()) tip += (tip.empty() ? "" : "\n") + a.billing.note;
      std::string v = util::fmt_date(next, "%b %d"), in = days <= 1 ? "soon" : std::to_string(days) + " days";
      if (a.billing.price > 0) {
        char pr[32];
        snprintf(pr, sizeof pr, "$%.2f, ", a.billing.price);
        in = pr + in;
      }
      ui::fact(IC_CARD, ui::tint(6), "Next payment", v, 0, tip.empty() ? nullptr : tip.c_str(), in);
    } else ui::fact(IC_CARD, ui::tint(6), "Next payment", "unknown", faint, "Set the renewal date once with the Billing button below.");

    ImGui::PopStyleVar();
    need_now = std::max(need_now, ImGui::GetCursorPosY());

    ImGui::SetCursorPosY(card_h - S(14) - foot);
    float bw = (iw - S(8)) / 3;
    bool narrow = bw < ui::text_w(IC_REFRESH " Refresh", ImGui::GetFont(), ImGui::GetFontSize()) + S(14);
    if (ui::button(narrow ? IC_PENCIL : IC_PENCIL " Billing", ImVec2(bw, 0))) {
      billing_account = i;
      show_billing = true;
    }
    ImGui::SameLine(0, S(4));
    if (narrow && ImGui::IsItemHovered()) ui::tooltip("Billing");
    if (ui::button(narrow ? IC_REFRESH : IC_REFRESH " Refresh", ImVec2(bw, 0), false, !u.fetching)) acc.poll(i);
    if (narrow && ImGui::IsItemHovered()) ui::tooltip("Refresh");
    ImGui::SameLine(0, S(4));
    if (ui::button(IC_ELLIPSIS, ImVec2(bw, 0))) ImGui::OpenPopup("more");
    if (ImGui::BeginPopup("more")) {
      if (ui::menu_item("Use for new sessions", nullptr, acc.active == i)) {
        acc.active = i;
        save_config();
      }
      if (ui::menu_item(IC_SIGN_IN "  Log in again")) acc.login(i);
      if (ui::menu_item(IC_EXTERNAL "  Billing page (claude.ai)")) open_as_account(a, "https://claude.ai/settings/billing");
      if (ui::menu_item(IC_EXTERNAL "  Usage page (claude.ai)")) open_as_account(a, "https://claude.ai/settings/usage");
      if (ImGui::IsItemHovered())
        ui::tooltip("Opens in this account's own browser window (signed in separately), so it shows this account.");
      ImGui::EndPopup();
    }
    ui::card_end();
    ImGui::PopID();
  }

  if (std::abs(need_now - need) > 1) need = need_now, wake_ui();

  ImGui::Dummy(ImVec2(0, S(10)));
  static int metric = 0;
  auto val = [&](const TokCount& c) {
    return metric == 0 ? c.cost() : metric == 1 ? c.total() : metric == 2 ? c.input + c.output + c.cache_write : c.output;
  };
  auto show = [&](double v) { return metric == 0 ? util::fmt_money(v) : util::fmt_tokens(v); };
  TokCount t_today, t_week, t_month, t_all;
  std::map<std::string, TokCount> month_by_acct;
  for (auto& [day, accs] : snap.days)
    for (auto& [uuid, c] : accs) {
      t_all.add(c);
      if (day == today) t_today.add(c);
      if (day >= wk) t_week.add(c);
      if (day.substr(0, 7) == month) t_month.add(c), month_by_acct[uuid].add(c);
    }
  std::string tip =
      "Counted from your Claude Code transcripts, every account together.\n"
      "API cost is an estimate: what the same tokens would cost at Anthropic's API prices (December 2026). Your plan doesn't bill you for it.";
  if (!snap.others.empty())
    tip += "\nTogether with " + util::join(snap.others, ", ") + ": linked computers tell each other what they counted. What the other one counted last stays in when it's off.";
  else if (remote::have_pc() || remote::serving())
    tip += "\nOnly this computer so far. The linked one's tokens are added when the two are connected.";
  if (t_all.unpriced > 0) tip += "\n" + util::fmt_tokens(t_all.unpriced) + " tokens are not in the cost: no price known for their model.";
  head(IC_DOLLAR, ui::tint(3), snap.others.empty() ? "Tokens and API cost" : snap.others.size() == 1 ? "Tokens and API cost, both computers" : "Tokens and API cost, all computers", tip.c_str());
  if (snap.scanning && snap.days.empty()) {
    ImGui::SameLine(0, S(12));
    ui::spinner(S(8), accent);
    ImGui::SameLine();
    ui::text("Reading your session history…", F.ui, ts * 0.9f, dim);
  }
  {
    const char* ml[] = {"API cost", "All tokens", "Without cache reads", "Output only"};
    float mw = S(430), left = ImGui::GetContentRegionAvail().x;
    if (left < mw + S(8)) ImGui::NewLine(), mw = std::min(mw, aw);
    else ImGui::SetCursorPosX(ImGui::GetCursorPosX() + left - mw);
    ui::segmented("metric", &metric, ml, 4, mw);
  }
  ImGui::Dummy(ImVec2(0, S(4)));
  int tper = aw > S(620) ? 4 : 2;
  float tile_w = (aw - gap * (tper - 1)) / tper;
  struct T {
    const char *icon, *label;
    TokCount* c;
    int tint;
  } tiles[] = {{IC_CLOCK, "Today", &t_today, 1}, {IC_CALENDAR, "Last 7 days", &t_week, 0}, {IC_CALENDAR, "This month", &t_month, 2}, {IC_CHART, "All time", &t_all, 3}};
  for (int i = 0; i < 4; i++) {
    if (i % tper) ImGui::SameLine(0, gap);
    else if (i) ImGui::Dummy(ImVec2(0, gap - 2 * ImGui::GetStyle().ItemSpacing.y));
    TokCount& c = *tiles[i].c;
    std::string replies = std::to_string(c.messages) + (c.messages == 1 ? " reply" : " replies");
    number_tile(tiles[i].label, tiles[i].icon, ui::tint(tiles[i].tint), tiles[i].label, show(val(c)),
                (metric == 0 ? util::fmt_tokens(c.total()) + " tokens" : util::fmt_money(c.cost())) + "  ·  " + replies, tile_w);
  }
  ImGui::Dummy(ImVec2(0, S(2)));

  auto axis = [](double v, char* buf, int sz, void* money) {
    return money ? snprintf(buf, sz, v >= 10 || v == 0 ? "$%.0f" : "$%.2f", v) : snprintf(buf, sz, "%s", util::fmt_tokens(v).c_str());
  };
  ImGui::PushFont(F.ui, ts * 0.78f);
  void* money = metric == 0 ? (void*)1 : nullptr;
  auto who = [&](const std::string& uuid) { return acc.find_by_uuid(uuid); };

  {
    ui::card_begin("daily", ImVec2(aw, S(280)), panel2);
    ui::box_title(IC_CHART, ui::tint(0), "Per day", "last 30 days");
    const int nd = 30;
    int groups = (int)acc.list.size() + 1;
    std::vector<double> xs(nd), vals((size_t)groups * nd, 0.0);
    std::vector<std::string> labels(nd), dates(nd);
    std::vector<const char*> lp(nd);
    for (int d = 0; d < nd; d++) {
      double t = util::now() - (nd - 1 - d) * 86400.0;
      xs[d] = d;
      dates[d] = util::fmt_date(t, "%a %b %d");
      labels[d] = d % 5 == 4 ? util::fmt_date(t, "%b %d") : "";
      lp[d] = labels[d].c_str();
      auto it = snap.days.find(util::day_key(t));
      if (it == snap.days.end()) continue;
      for (auto& [uuid, c] : it->second) {
        int ai = who(uuid);
        vals[(size_t)(ai < 0 ? groups - 1 : ai) * nd + d] += val(c);
      }
    }
    auto name = [&](int g) { return g < (int)acc.list.size() ? acc.list[g].name : std::string("Other / unknown"); };
    auto color = [&](int g) { return g < (int)acc.list.size() ? account_color(acc.list[g].color) : faint; };
    if (ImPlot::BeginPlot("##daily", ImVec2(-1, -1), ImPlotFlags_NoMouseText | ImPlotFlags_NoMenus | ImPlotFlags_NoBoxSelect)) {
      ImPlot::SetupAxes(nullptr, nullptr, ImPlotAxisFlags_NoGridLines | ImPlotAxisFlags_Lock, ImPlotAxisFlags_AutoFit);
      ImPlot::SetupAxisTicks(ImAxis_X1, xs.data(), nd, lp.data());
      ImPlot::SetupAxisLimits(ImAxis_X1, -0.7, nd - 0.3, ImPlotCond_Always);
      ImPlot::SetupAxisFormat(ImAxis_Y1, axis, money);
      ImPlot::SetupLegend(ImPlotLocation_NorthWest, ImPlotLegendFlags_Outside | ImPlotLegendFlags_Horizontal | ImPlotLegendFlags_NoButtons);
      // drawn tallest first so each layer stays visible
      std::vector<std::vector<double>> tops(groups, std::vector<double>(nd, 0.0));
      std::vector<bool> any(groups, false);
      for (int d = 0; d < nd; d++) {
        double sum = 0;
        for (int g = 0; g < groups; g++) {
          double v = vals[(size_t)g * nd + d];
          tops[g][d] = sum += v;
          any[g] = any[g] || v > 0;
        }
      }
      for (int g = groups - 1; g >= 0; g--) {
        if (!any[g]) continue;
        ImPlotSpec spec;
        spec.FillColor = spec.LineColor = v4(color(g));
        spec.LineWeight = 0;
        ImPlot::PlotBars(name(g).c_str(), xs.data(), tops[g].data(), nd, 0.7, spec);
      }
      if (ImPlot::IsPlotHovered()) {
        int d = (int)std::lround(ImPlot::GetPlotMousePos().x);
        if (d >= 0 && d < nd) {
          std::string t = dates[d] + "   " + show(tops[groups - 1][d]);
          for (int g = 0; g < groups; g++)
            if (double v = vals[(size_t)g * nd + d]; v > 0) t += "\n" + name(g) + "   " + show(v);
          ui::tooltip(t.c_str());
        }
      }
      ImPlot::EndPlot();
    }
    ui::card_end();
  }

  ImGui::Dummy(ImVec2(0, 0));
  int cols = aw > S(620) ? 3 : 1;
  float third = (aw - gap * (cols - 1)) / cols, ch = S(258);
  {
    ui::card_begin("monthly", ImVec2(third, ch), panel2);
    ui::box_title(IC_CALENDAR, ui::tint(2), "Per month");
    std::map<std::string, double> months;
    for (auto& [day, accs] : snap.days)
      for (auto& [uuid, c] : accs) months[day.substr(0, 7)] += val(c);
    std::vector<double> xs, ys;
    std::vector<std::string> labels;
    int skip = std::max(0, (int)months.size() - 12);
    for (auto& [m, v] : months) {
      if (skip-- > 0) continue;
      xs.push_back((double)xs.size());
      ys.push_back(v);
      labels.push_back(m.substr(5) + "/" + m.substr(2, 2));
    }
    std::vector<const char*> lp;
    for (auto& l : labels) lp.push_back(l.c_str());
    if (ImPlot::BeginPlot("##monthly", ImVec2(-1, -1), ImPlotFlags_NoMouseText | ImPlotFlags_NoLegend | ImPlotFlags_NoMenus | ImPlotFlags_NoBoxSelect)) {
      ImPlot::SetupAxes(nullptr, nullptr, ImPlotAxisFlags_NoGridLines | ImPlotAxisFlags_Lock, ImPlotAxisFlags_AutoFit);
      if (!xs.empty()) {
        ImPlot::SetupAxisTicks(ImAxis_X1, xs.data(), (int)xs.size(), lp.data());
        ImPlot::SetupAxisLimits(ImAxis_X1, -0.7, xs.size() - 0.3, ImPlotCond_Always);
      }
      ImPlot::SetupAxisFormat(ImAxis_Y1, axis, money);
      ImPlotSpec spec;
      spec.FillColor = v4(ui::tint(2));
      spec.LineWeight = 0;
      if (!xs.empty()) ImPlot::PlotBars("months", xs.data(), ys.data(), (int)xs.size(), 0.6, spec);
      if (int m = (int)std::lround(ImPlot::GetPlotMousePos().x); ImPlot::IsPlotHovered() && m >= 0 && m < (int)ys.size())
        ui::tooltip((labels[m] + "   " + show(ys[m])).c_str());
      ImPlot::EndPlot();
    }
    ui::card_end();
  }
  if (cols > 1) ImGui::SameLine(0, gap);
  {
    ui::card_begin("by_account", ImVec2(third, ch), panel2);
    ui::box_title(IC_USERS, ui::tint(1), "By account", "this month");
    std::vector<std::pair<std::string, TokCount>> as(month_by_acct.begin(), month_by_acct.end());
    std::sort(as.begin(), as.end(), [&](auto& a, auto& b) { return val(a.second) > val(b.second); });
    double mx = as.empty() ? 0 : val(as[0].second);
    for (auto& [uuid, c] : as) {
      int ai = who(uuid);
      ImGui::PushID(uuid.c_str());
      share_line("", ai >= 0 ? account_color(acc.list[ai].color) : faint, ai >= 0 ? acc.list[ai].name : "Other / unknown", show(val(c)), mx > 0 ? val(c) / mx : 0);
      ImGui::PopID();
    }
    if (as.empty()) ui::text("Nothing yet this month", F.ui, ts * 0.84f, faint);
    ui::card_end();
  }
  if (cols > 1) ImGui::SameLine(0, gap);
  {
    ui::card_begin("by_model", ImVec2(third, ch), panel2);
    ui::box_title(IC_ROBOT, ui::tint(3), "By model", "all time");
    std::vector<std::pair<std::string, TokCount>> ms(snap.models.begin(), snap.models.end());
    std::sort(ms.begin(), ms.end(), [&](auto& a, auto& b) { return val(a.second) > val(b.second); });
    double mx = ms.empty() ? 0 : val(ms[0].second);
    int shown = 0;
    for (auto& [m, c] : ms) {
      if (shown++ >= 6) break;
      ImGui::PushID(m.c_str());
      share_line("", ui::tint_for(m), util::model_label(m), metric == 0 && c.unpriced > 0 && c.cost() <= 0 ? "no price" : show(val(c)), mx > 0 ? val(c) / mx : 0);
      ImGui::PopID();
    }
    ui::card_end();
  }
  ImGui::PopFont();
  ImGui::Dummy(ImVec2(0, S(16)));
  ImGui::EndChild();
  ImGui::PopStyleVar();
}
