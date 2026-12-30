#pragma once
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <functional>
#include <future>
#include <set>

#include "plat.h"
#include "remote.h"
#include "update.h"
#include "accounts.h"
#include "proc.h"
#include "imgui.h"
#include "session.h"
#include "store.h"
#include "theme.h"

struct Job {  // a short headless `claude -p` run
  std::unique_ptr<Proc> proc;
  std::string label, out;
  double started = 0;
  std::function<void(bool ok, const std::string& out)> done;
};

struct FileDiff {
  std::string path, diff;
  int add = 0, del = 0;  // -1 = binary
  bool loaded = false, loading = false;
};
struct GitInfo {
  bool is_repo = false, loading = false, upstream = false, worktree = false, known = false;
  double checked = 0;
  std::string root, branch, remote, last;
  int ahead = 0, behind = 0;
  std::vector<std::pair<std::string, std::string>> files;  // status, path
};
struct GitCfg {
  std::string mode = "off";  // off | commit | push
  bool auto_init = true, github = false, private_repo = true, ai_messages = false;
};

struct Notification {
  double t = 0;
  std::string title, body, session;
};
struct UsageSample {
  double t = 0, pct = 0, reset = 0;
};
struct UsageAlert {
  int level = 0;
  double reset = 0;
};
struct Problem {
  std::string file;
  int line = 0;
  std::string kind, msg;
};
struct Voice {
  std::unique_ptr<Proc> rec;
  std::string wav, session;
  double started = 0;
  bool stopping = false;
};

struct HandoffSrc {
  std::string id, cwd, title;
  int account = 0;
  std::string model, effort;
  bool handoff = false;
  std::string handoff_path;
  Session* live = nullptr;
  std::string extra;
  std::string ready;  // a handoff already written (by the wrap-up): use it instead of writing one
  int docs = 0;  // 0 not decided, 1 done or not wanted, 2 wanted
  bool wait = false;
  std::string note;
  bool by_limit = false;
};

bool looks_like_handoff(const std::string& doc);
std::string handoff_topic(const std::string& doc);
bool own_handoff(const std::string& cwd);
std::string continued_title(std::string t);

struct HandoffPlan {
  bool side = false;
  std::string model, effort, why;
  double ctx = 0;
};

struct SwarmCfg {
  std::string task, model = "sonnet", effort = "medium";
  int agents = 0;  // 0 = let Claude decide
  int mode = 0;  // 0 split the work, 1 compete on approaches
  bool worktrees = false;
};

enum class View { Chat, Projects, Library, Search, Usage, Agents, Commands, Plugins, Settings, Machines, Today, Board, Help, Models };

struct PageLook {
  const char* icon;
  ImU32 col;
  const char *name, *desc;
};
PageLook page_look(View v);
struct FileLook {
  const char* icon;
  ImU32 col;
};
FileLook file_look(const std::string& path, bool dir = false);
std::string chat_doing(Session* s);

struct Composer {
  std::string text;
  std::vector<std::string> attachments;
  std::vector<std::string> files;  // sent as @path mentions
  int slash_sel = 0;
  bool focus = false;
  bool select_all = false;
  bool refocus = false;
  int caret = 0, caret_len = 0;
  double active_t = -1;  // when the box last had the keyboard; -1: left on purpose
  std::vector<ImWchar> pending;
  std::vector<std::string> history;
  int hist_pos = -1;
  bool editing = false;
  std::string put_by;
  std::vector<std::string> put_by_attachments, put_by_files;
  std::string replaces;  // uuid of a message Claude has read already
  void edit(const std::string& t, const std::vector<std::string>& images = {});
  void end_edit();
};

struct Toast {
  std::string text;
  ImU32 color;
  double until;
};

std::string whisper_setup_script();

struct App {
  Store store;
  Accounts acc;
  std::vector<std::unique_ptr<Session>> sessions;
  int current = -1;
  std::string project;
  View view = View::Chat;
  bool right_panel = true;
  int right_tab = 6;  // 0 context, 1 agents, 2 artifacts, 3 info, 4 changes, 5 plan, 6 progress
  std::string claude;
  std::map<const Session*, Composer> composers;
  std::vector<Toast> toasts;
  float sidebar_w = 0, right_w = 0;
  bool focused = true;
  double last_frame = 0;

  bool show_new_project = false, show_open_folder = false, show_billing = false, show_rename = false;
  bool show_select = false, show_swarm = false, show_wizard = false;
  SwarmCfg swarm;
  std::vector<std::unique_ptr<Job>> jobs;
  std::vector<std::pair<double, std::function<void()>>> timers;
  int billing_account = 0;
  std::string select_text;
  std::string rename_target_id;
  char rename_buf[256] = {};

  void init();
  void frame(float w, float h);
  void shutdown();
  bool pump();
  bool animating();

  Session* cur() { return current >= 0 && current < (int)sessions.size() ? sessions[current].get() : nullptr; }
  Session* find(const std::string& id);
  Session* open_session(const SessionInfo& si);
  Session* new_session(const std::string& project, const std::string& first_prompt = "", int account = -1,
                       const std::string& model = "", const std::string& effort = "");
  void close_session(int idx);
  void select(Session* s);
  bool start(Session* s);
  void inherit_settings(const std::string& from_id, Session* n);
  void switch_account(Session* s, int account, bool force = false);
  bool multi() const { return acc.list.size() > 1; }
  void remove_account(int i);
  void continue_fresh(Session* s);
  void continue_from(const HandoffSrc& from);
  HandoffPlan plan_handoff(const HandoffSrc& src);
  void write_handoff(const HandoffSrc& src, std::function<void(const std::string& path)> done, std::function<void()> fail = nullptr);
  void write_handoff_job(const HandoffSrc& src, const HandoffPlan& p, std::function<bool(const std::string&)> save,
                         std::function<void()> fail, int skip);
  bool acc_limited(int account) const;
  int handoff_account(int preferred, int skip) const;  // -1: every account is at its limit
  void agent_args(LaunchCfg& c, const std::string& cwd);
  void ask_rename(const std::string& id, const std::string& title);
  void rename_live(Session* s, const std::string& title);
  std::string name_after(const std::string& id, const std::string& cwd, const std::string& topic);
  void save_title(Session* s);
  void run_job(const std::string& label, const std::vector<std::string>& argv, int account, const std::string& cwd,
               std::function<void(bool, const std::string&)> done);
  void after(double seconds, std::function<void()> fn);
  int job_exit = 0;
  std::string job_out, job_err;
  void run_cmd(const std::vector<std::string>& argv, const std::string& cwd,
               std::function<void(int code, const std::string& out, const std::string& err)> done);

  std::map<std::string, bool> snap_ok;
  std::map<std::string, std::future<bool>> snap_look;
  void snapshots_look(const std::string& cwd);
  std::map<Session*, std::vector<FileDiff>> diffs;
  std::map<Session*, double> diff_time;
  bool diff_dirty = false, diff_busy = false;
  std::map<std::string, GitInfo> git_info;
  std::string shadow_dir(const std::string& cwd);
  bool snapshots_enabled(const std::string& cwd);
  void snapshot(const std::string& cwd, const std::string& label, std::function<void(const std::string&)> done);
  void before_send(Session* s);
  void restore_snapshot(Session* s, const std::string& target, bool is_redo, std::function<void(bool)> done = nullptr);
  void edit_message(Session* s, int item_idx);
  bool rewind(Session* s, const std::string& uuid);
  void branch_from(Session* s, int item_idx, bool edit_prompt);
  void refresh_diff(Session* s);
  void load_file_diff(Session* s, const std::string& path);
  void revert_file(Session* s, const std::string& path);
  GitCfg git_cfg(Session* s);
  void refresh_git(const std::string& cwd);
  void ensure_repo(const std::string& cwd, std::function<void(bool)> done);
  void git_commit(const std::string& cwd, const std::string& message, bool push, bool quiet, std::function<void(bool)> done);
  void git_push(const std::string& cwd, bool quiet, std::function<void(bool)> done);
  void suggest_commit_message(Session* s, const std::string& cwd, std::function<void(const std::string&)> done);
  void git_after_turn(Session* s);
  void new_worktree_session(const std::string& repo_dir, const std::string& name, const std::string& prompt = "",
                            std::function<void(Session*)> done = nullptr, const std::string& title = "", std::function<void()> fail = nullptr,
                            const std::string& card = "");
  void merge_worktree(Session* s);
  void draw_changes_tab(Session* s, float w);

  std::vector<Notification> notifications;
  std::map<int, std::vector<UsageSample>> usage_hist;
  std::map<int, UsageAlert> usage_alert;
  std::string fill_prompt, fill_target;
  std::vector<std::string> fill_vals;
  bool fill_open = false;
  std::map<std::string, std::vector<Problem>> problems;
  std::set<std::string> checking;
  Voice voice;
  void draw_plan_tab(Session* s, float w);
  void notify(const std::string& title, const std::string& body, Session* s);
  void sample_usage();
  void write_limits();
  std::string forecast(int account);
  std::string next_cost(Session* s, bool* cold = nullptr);
  void run_schedules();
  void pump_extras();
  std::string docs_prompt(const std::string& cwd);
  void update_docs(Session* s);
  struct DocsFirst {
    HandoffSrc src;
    size_t from = 0;
    bool sent = false;
    double idle = 0;
    int then = 0;  // 0 fresh session, 1 compact, 2 close
  };
  std::map<std::string, DocsFirst> docs_first;
  bool docs_before_fresh(HandoffSrc& src);
  bool account_tied(Session* s);
  bool docs_behind(Session* s);
  void compact_session(Session* s);
  bool close_with_docs(Session* s);
  void ask_fresh(Session* s);
  std::string close_ask;
  void draw_close_ask();
  double account_free_at(int a);
  int soonest_account(double* when, Session* s);
  double full_until(int a, Session* s);
  double next_reset(int a, Session* s);
  struct LimitWait {
    int account = -1;
    double at = 0;  // 0: as soon as the chat is idle
    std::string ready;
    bool fresh = false, go_on = true;
    bool any = false;
    bool chosen = false;
  };
  struct LimitAsk {
    double until = 0;
    size_t items = 0;
  };
  std::map<std::string, LimitWait> limit_wait;
  std::map<std::string, LimitAsk> limit_ask;
  std::map<std::string, bool> go_on_there;
  std::string limit_how(Session* s);  // ask, here, here_fresh, rotate, rotate_fresh
  std::string limit_how_text(const std::string& how, int account);
  bool limit_how_ui(const char* id, std::string& how, bool* on, int account, float w);
  std::map<std::string, std::string> away_pick;
  std::string plan_text(Session* s, const LimitWait& w);
  void set_plan(Session* s, const LimitWait& w);
  void save_plan(Session* s);
  void drop_plan(Session* s);
  void restore_plan(Session* s);
  void reopen_planned();
  void choose_next(Session* s, LimitWait w);
  void go_here(Session* s, const std::string& prompt, const std::string& note);
  bool use_rest(Session* s, const std::string& ready, bool fresh);
  std::string low_note(int account);
  void ask_next(Session* s, bool fresh, int account, bool later, bool limit = false, bool wait = false);
  void ask_next_closed(const SessionInfo& si, int account);
  void pop_next(Session* s);
  void draw_next_modal();
  void draw_limit_card(Session* s, float w);
  bool warned(Session* s, double reset);
  void mark_warned(Session* s, double reset);
  void skip_old_warning(Session* s);
  struct Wrapping {
    std::string path;
    double idle = 0;
    bool limit = false;
  };
  std::map<std::string, Wrapping> wrapping;
  std::map<std::string, std::pair<std::string, size_t>> wrap_file;
  std::map<std::string, size_t> limit_moved;
  void limit_next(Session* s, const std::string& ready);
  void limit_go(Session* s);
  std::string limit_plan_text(Session* s);
  void docs_first_check();
  std::string session_markdown(Session* s);
  void export_session(Session* s, bool html);
  json project_defaults(const std::string& cwd);
  json& project_defaults_rw(const std::string& cwd);
  void apply_project_defaults(Session* s);
  void draw_project_defaults(const std::string& proj);
  void draw_memory_editor(const std::string& proj);
  void seed_prompts();
  void merge_queued_prompts();
  void use_prompt(const std::string& text, Session* s);
  void draw_fill_modal();
  void draw_library(float w, float h);
  void draw_search(float w, float h);
  void draw_plugins(float w, float h);
  void run_check(Session* s, std::function<void(bool passed)> done = nullptr);
  void draw_problems(Session* s, float w);
  std::string whisper_bin();
  std::string whisper_model();
  void toggle_voice(Session* s);
  void pump_voice();

  void note_limit(Session* s, double resets_at, const std::string& kind);
  bool auto_continue(Session* s);
  void pump_limits();
  void draw_progress_tab(Session* s, float w, bool expanded);
  void snapshot_progress(Session* s);
  bool show_progress_big = false;
  void draw_progress_window();
  void draw_actions_menu(Session* s);
  void run_action(Session* s, const json& a);
  std::string action_log, action_title;
  bool action_busy = false, show_action_log = false;
  void draw_action_log();
  bool show_palette = false;
  void draw_palette();
  
  bool is_model_file(const std::string& p);
  void open_model(const std::string& path);
  void draw_model(const std::string& path, float w, float h);
  void draw_model_window();
  void open_model_page(const std::string& path);
  void draw_models(float w, float h);
  std::vector<std::string> project_models(const std::string& cwd);
  void cad_autoview_pump();
  std::vector<std::pair<std::string, std::string>> tb_overflow;
  std::string tb_click;
  void open_help(const std::string& section = "");
  void draw_help(float W, float H);
  void open_settings(const std::string& page = "");
  void resume_in_terminal(const std::string& cwd, const std::string& id, int account);
  bool agent_installed(const std::string& name);
  bool install_agent_preset(const std::string& name, bool project_scope);
  void draw_agent_presets(float w);
  void open_goal(int tab = 0);
  void draw_goal_modal();
  void open_review(int action = -1, int scope = -1);
  void draw_review_modal();
  void start_review(Session* s, int action, int scope, int where, const std::string& model, bool fix,
                    const std::string& focus);
  std::string check_command(Session* s);
  bool wrap_up(Session* s);
  void wrap_up_now(Session* s, const std::string& why, bool limit = false);
  void pump_wrapup();
  double agent_room(const std::string& model, double ctx);
  double agents_room(int account);
  std::string usage_close(Session* s, double room, double* reset = nullptr);
  std::string may_spawn(Session* s, const std::string& model);
  void stop_agents(Session* s, const std::string& why, double until);
  void pump_agents();
  void draw_limit_menu(Session* s);
  void draw_status_chips(Session* s, float x_end);
  bool draw_activity(Session* s, float x0, float x_end, float cy);
  std::string progress_text(Session* s);
  std::string editor_cmd();
  void open_in_editor(const std::string& path, int line);
  void claude_in_terminal(const std::string& cwd, int account, const std::string& arg);
  void draw_hooks_settings(ojson& doc, bool& dirty);
  std::string preview_png(const std::string& path);
  void remember_fact(Session* s, const std::string& text);
  void pump_recovery();
  void draw_recovery_modal();
  void preview_render(Session* s);
  void pump_preview();
  void preview_open(Session* s, const std::string& target);
  void draw_preview_tab(Session* s, float w);
  void draw_preview_window();
  bool preview_wide = false;
  std::string split_a, split_b;
  bool split_on = false;
  void draw_split_menu(Session* s);
  bool draw_split(float w, float h);
  void pump_pr();
  bool pr_chip(Session* s, std::string& label, ImU32& col, std::string& tip);
  void draw_pr_menu(Session* s);
  void draw_pr_merge_modal();
  void worktree_setup(Session* s, const std::string& root);
  bool show_diff_window = false;
  void draw_diff_window();
  void open_cloud(Session* s);
  void draw_cloud_modal();
  void draw_machines(float W, float H);
  void draw_today(float W, float H);
  bool feat(const char* key);
  bool token_saver_on();
  void pump_forecast();
  void pump_spacing();
  void forget_spacing();
  void forget_forecast();
  void draw_spacing();
  std::map<int, double> space_plan;
  double forecast_eta(int account);
  std::string forecast_text(int account);
  void memory_after_turn(Session* s);
  std::string memory_note(const std::string& cwd, const std::string& sid);
  void guard_args(std::vector<std::string>& args);
  void draw_board(float W, float H);
  json& board();
  json* board_card(const std::string& id);
  json* board_card_of(const std::string& sid);
  std::string board_add(const std::string& proj, const std::string& title, const std::string& prompt, bool wt);
  void board_move(const std::string& id, int col, std::string before);
  void board_start(const std::string& id);
  void board_open(const std::string& id);
  void board_edit(const std::string& id, const std::string& proj);
  void board_delete(const std::vector<std::string>& ids);
  bool board_undo();
  void pump_board_inbox();
  void board_follow(const std::string& from, Session* to);
  std::pair<std::string, ImU32> board_status(const json& card);
  std::string project_label(const std::string& path);
  ImU32 project_color(const std::string& path);
  void open_bestof();
  void draw_bestof_modal();
  void open_timeline();
  void draw_timeline_modal();
  void draw_token_tools();
  void pump_drafts(bool flush = false);
  bool todo_on(Session* s);
  void set_todo(Session* s, bool on);
  std::string todo_instructions() const;
  bool team_on(Session* s);
  bool team_project(const std::string& cwd);
  void set_team(Session* s, bool on);
  std::string team_instructions(Session* s);
  bool ensure_team_agents();
  bool overnight_on(Session* s);
  std::string overnight_instructions(Session* s);
  void start_overnight(Session* s, int hours, bool now = false, const std::string& how = "");
  void stop_overnight(Session* s, bool times_up = false);
  void pump_overnight();
  bool nonstop_on(Session* s);
  bool unattended(Session* s) { return overnight_on(s) || nonstop_on(s); }
  std::string nonstop_instructions();
  void set_nonstop(Session* s, bool on);
  std::string next_name;
  std::string next_card;
  bool next_behind = false;
  std::string heir_of;
  void take_modes(const std::string& from, Session* n);
  json open_tasks(const std::string& from);
  void bring_tasks(const std::string& from, Session* to);
  std::vector<std::pair<std::string, std::string>> todos(Session* s);
  std::string handover_note(Session* old);
  void retire(Session* s);
  void take_back(Session* s);
  Session* heir(Session* s);
  void move_leftovers(Session* from, Session* to);
  void pump_retired();
  void goal_check(Session* s);
  void draw_handoff_button(Session* s, float w);
  void token_env(std::vector<std::string>& env);
  void claude_in_terminal(const std::string& cwd, int account, const std::vector<std::string>& args);
  void undo_notes(Session* s, std::string& t);
  void take_back(Session* s, const std::string& uuid, bool edit);
  int msg_mode(Session* s);
  std::string ask_planning_note(Session& s);
  bool apply_msg_mode(Session* s, std::string& t);
  void quick_answer(Session* s, const std::string& q);
  void draw_quick_answer();
  void draw_mode_button(Session* s);
  struct {
    std::string q, a;
    bool busy = false, open = false;
  } quick;
  std::vector<std::string> project_pages(const std::string& cwd);
  static const char* kTokenNote;
  bool token_saver(Session* s);
  bool cache_warm(Session* s);
  double context_window(Session* s);
  bool request_switch(Session* s, const std::string& model, const std::string& effort);
  bool guard_send(Session* s, Composer& c, const std::string& priority);
  bool guard_new_model(Session* s, Composer& c, const std::string& priority);
  void held_send_check();
  void draw_guard_modal();
  bool guard_switch_account(Session* s, int account);
  void context_check(Session* s);
  void draw_savings_card(Session* s, float w);
  void draw_coach(Session* s, float w);
  void draw_agent_watch();
  std::string view_img;
  void draw_image_viewer();
  std::string continue_prompt(const std::string& id, const std::string& path);
  bool has_rule(const char* key);
  void add_rule(const char* key, const std::string& line);
  void open_research(const std::string& topic);
  void draw_research_modal();
  void open_overnight();
  void draw_overnight_modal();
  void draw_commands_menu(Session* s);
  void reset_autofix(Session* s);
  void auto_check_after_turn(Session* s);
  void draw_system_check();
  std::string default_check(const std::string& dir);
  bool term_open = false;
  bool terminal_focused = false;
  void draw_terminal(Session* s, float x, float y, float w, float h);
  bool pump_jobs();
  std::unique_ptr<Proc> action_proc;
  void pump_action();
  void launch_swarm(Session* s, const SwarmCfg& c);
  void draw_swarm_modal();
  bool handle_remote_prompt(Session* s, const std::string& text);
  std::string limits_summary();
  void draw_remote_popup(Session* s);
  void draw_project_wizard();
  std::string preview_path;
  Session* library_pick = nullptr;
  void set_account_picture(int i, const std::string& from);
  void account_tile_button(int i, ImVec2 p, float size);
  void open_picker(bool images_only, std::function<void(const std::vector<std::string>&)> done);
  void draw_picker();
  void open_annotator(const std::string& path, std::function<void(const std::string&)> done);
  void draw_annotator();
  std::string take_screenshot();
  std::string camera_device();
  void capture_camera(std::function<void(const std::string&)> done);
  std::string paste_clipboard_image();
  void copy_picture(const std::string& path, const std::string& svg_text = "");
  void add_attachments(Composer& c, const std::vector<std::string>& paths);
  float attachments_height(const Composer& c);
  void draw_attachments(Composer& c, float w);
  void attach_menu(Session* s, Composer& c);
  void pick_up(const SessionInfo& si);
  void progress_report(Session* s);
  void set_handoff(Session* s, bool on);
  void submit(Session* s, Composer& c, const std::string& priority);
  bool run_app_command(Session* s, const std::string& line);
  void set_project(const std::string& path);
  void toast(const std::string& text, ImU32 color = 0);
  void open_html(const std::string& html, const std::string& title);
  void open_mermaid(const std::string& src);
  void open_path(const std::string& path);
  std::string find_path(const std::string& path);
  void open_browser(const std::string& path, const std::string& anchor = "");
  void save_config();
  LaunchCfg launch_cfg(Session& s);
  std::string handoff_instructions(const Session& s) const;

  void draw_topbar(float w);
  struct Streak {
    int days = 0, best = 0;
    bool today = false, week[7] = {};  // the last seven days, today last
  };
  Streak streak();
  void streak_mark();
  void streak_merge(const json& days);
  static std::string streak_tip(const Streak& k);
  float draw_streak_pill(float right, float cy);  // right 0: only its width
  float draw_streak_week(ImVec2 p, float h);  // h 0: only its width
  void draw_sidebar(float h);
  void draw_chat(Session* s, float w, float h);
  void draw_right(Session* s, float w, float h);
  void draw_projects(float w, float h);
  void draw_usage(float w, float h);
  void draw_settings(float w, float h);
  void draw_agents_lib(float w, float h);
  void draw_commands_lib(float w, float h);
  void draw_modals();
  void draw_toasts(float w, float h);
  void draw_welcome(float w, float h);
};

extern App* g_app;

std::vector<double> spaced_starts(const std::vector<double>& free_at);

const char* agent_icon(const std::string& name);
std::vector<std::string> wrap_lines(std::string s, ImFont* f, float size, float w, int lines);
std::string account_initial(const std::string& name);

namespace ui {
void text(const char* s, ImFont* f = nullptr, float size = 0, ImU32 col = 0);
void textf(ImFont* f, float size, ImU32 col, const char* fmt, ...);
float text_w(const char* s, ImFont* f = nullptr, float size = 0);
bool icon_button(const char* id, const char* icon, const char* tip = nullptr, bool active = false, float size = 0);
bool button(const char* label, ImVec2 size = ImVec2(0, 0), bool primary = false, bool enabled = true);
bool ghost_button(const char* label, ImVec2 size = ImVec2(0, 0));
void bar(float pct, ImU32 col, ImVec2 size, ImU32 bg = 0);
void badge(const char* s, ImU32 col, ImFont* f = nullptr);
bool fold(const char* id, const char* label, int count = -1, bool def_open = true, ImU32 col = 0, float w = 0);
void spinner(float r, ImU32 col, float thickness = 0);
void info(const char* tip);  // (i) on the same line, text on hover
float info_at(ImDrawList* dl, ImVec2 left_mid, const char* tip, float size = 0);
void wrap_tip(const char* s);
bool card_begin(const char* id, ImVec2 size, ImU32 bg = 0, float rounding = 0);
void card_end();
void tooltip(const char* s);
bool esc();
void vscroll_only();  // trackpads send sideways wheel steps too
void smooth_wheel(bool raw);  // before ImGui::NewFrame
bool wheel_moving();
bool wheel_up();
void raw_wheel();  // for things that count wheel steps themselves
void dot(ImU32 col, float r = 0);
bool segmented(const char* id, int* v, const char* const* labels, int n, float width = 0);
void qr(const std::string& text, float size);
ImU32 tint(int i);
ImU32 tint_for(const std::string& key);  // the same key always gives the same colour
struct Row {
  const char* icon = nullptr;
  ImU32 col = 0;
  bool tile = true, sel = false, card = false;
  const char* sub = nullptr;
  const char* right = nullptr;
  ImU32 right_col = 0;
  float w = 0, h = 0, keep = 0;  // keep: room at the right for the caller's buttons
  ImFont* font = nullptr;
  const char* tip = nullptr;
  bool busy = false;
};
bool row(const char* id, const char* title, const Row& r = {});
void tile_at(ImDrawList* dl, ImVec2 p, float size, const char* icon, ImU32 col);
void tile(const char* icon, ImU32 col, float size = 0);
void account_tile(ImDrawList* dl, ImVec2 p, float size, const Account& a);
bool toggle(const char* id, bool* v);
void busy_tile(ImDrawList* dl, ImVec2 p, float size, ImU32 col);
void box_begin(const char* id, float w);
void box_end();
void box_gap();  // between two boxes
bool menu_item(const char* label, const char* shortcut = nullptr, bool selected = false, bool enabled = true);
bool begin_menu(const char* label);  // if true, close with end_menu
void end_menu();
int swatches(const ImU32* col, int n, int sel);
bool input_hint(const char* label, const char* hint, std::string* s, int flags = 0);
bool icon_input(const char* id, const char* icon, const char* hint, std::string* s, float w = 0, bool enter = false);
bool input_area(const char* label, const char* hint, std::string* s, ImVec2 size, int flags = 0);
void box_title(const char* icon, ImU32 col, const char* title, const char* right = nullptr, ImU32 right_col = 0, const char* tip = nullptr);
void fact(const char* icon, ImU32 col, const char* name, const std::string& value, ImU32 value_col = 0, const char* tip = nullptr, const std::string& value2 = "", float value2_w = 0);
bool meter_row(const char* id, const char* icon, const char* name, double pct, ImU32 col, const char* tip);
bool search_box(const char* id, const char* hint, std::string* s, float w = 0, bool enter = false);
bool chip(const char* id, const char* label, bool on, ImU32 col = 0);
void chip_line(const char* next_label);
void heading(const char* s, ImU32 col = 0, const char* icon = nullptr);
void head(const char* icon, ImU32 col, const char* title, const char* sub = nullptr, float keep = 0, ImFont* font = nullptr);
bool begin_dialog(const char* id, int flags = 0);  // if true, close with ImGui::EndPopup
bool check(const char* label, bool* v);
void dialog_head(const char* icon, ImU32 col, const char* title, const char* tip = nullptr);
void empty(const char* icon, const char* title, const char* desc = nullptr, ImU32 col = 0);
void dtext(ImDrawList* dl, ImVec2 left_mid, const char* s, ImFont* f, float size, ImU32 col, float max_w = 0);
std::string fit(const char* s, ImFont* f, float size, float max_w);
}  // namespace ui

