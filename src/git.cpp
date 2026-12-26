#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <filesystem>
#include <functional>

#include "app.h"
#include "imgui_stdlib.h"
#include "markdown.h"

using namespace theme;
namespace fs = std::filesystem;
int run_blocking(const std::vector<std::string>& argv, const std::string& cwd);

void App::run_cmd(const std::vector<std::string>& argv, const std::string& cwd,
                  std::function<void(int code, const std::string& out, const std::string& err)> done) {
  auto j = std::make_unique<Job>();
  j->label = argv.empty() ? "" : argv[0];
  j->started = util::now();
  j->proc = std::make_unique<Proc>();
  std::string err;
  if (!j->proc->start(argv, {"GIT_TERMINAL_PROMPT=0", "GH_PROMPT_DISABLED=1"}, cwd, &err)) {
    if (done) done(127, "", err);
    return;
  }
  j->proc->close_stdin();
  j->done = [this, done](bool, const std::string&) {
    if (done) done(job_exit, job_out, job_err);
  };
  jobs.push_back(std::move(j));
}

namespace {
const char* kSh = "/bin/sh";

std::string hash_path(const std::string& p) {
  unsigned long long h = 1469598103934665603ULL;
  for (char c : p) h = (h ^ (unsigned char)c) * 1099511628211ULL;
  char b[32];
  snprintf(b, sizeof b, "%016llx", h);
  return b;
}

bool unsafe_dir(const std::string& d) {
  std::string h = util::home();
  if (plat::win && (d.size() <= 3 || d.starts_with(plat::temp_dir()) || util::lower(d).starts_with("c:/windows") || util::lower(d).starts_with("c:/program files")))
    return true;
  return d.empty() || d == "/" || d == h || d == h + "/" || d.starts_with("/tmp") || d == h + "/.config" ||
         d == h + "/Downloads" || d == h + "/Desktop" || d.starts_with("/usr") || d.starts_with("/etc");
}

uint64_t dir_size(const std::string& dir, uint64_t limit) {
  uint64_t total = 0;
  std::error_code ec;
  fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
  for (; it != end && !ec; it.increment(ec)) {
    auto name = it->path().filename().string();
    if (it->is_directory(ec)) {
      if (name == ".git" || name == "node_modules" || name == "build" || name == "target" || name == ".venv" ||
          name == "__pycache__" || name == ".gradle" || name == "dist" || name == ".cache")
        it.disable_recursion_pending();
      continue;
    }
    if (it->is_regular_file(ec)) total += it->file_size(ec);
    if (total > limit) break;
  }
  return total;
}

const char* kExcludes =
    ".git/\nnode_modules/\nbuild/\ntarget/\n.venv/\nvenv/\n__pycache__/\n.gradle/\ndist/\n.cache/\n*.o\n*.so\n*.a\n"
    "*.class\n*.pyc\n*.iso\n*.img\n*.zip\n*.tar*\n*.mp4\n*.mkv\n";

const char* kGitignore =
    "# secrets\n.env\n.env.*\n*.pem\n*.key\nid_rsa*\ncredentials.json\n.credentials.json\n\n# build output\nbuild/\n"
    "dist/\ntarget/\nnode_modules/\n__pycache__/\n.venv/\n.gradle/\n*.o\n\n# editor\n.idea/\n.vscode/\n.claude/settings.local.json\n";

}  // namespace

std::string App::shadow_dir(const std::string& cwd) {
  return util::home() + "/.cache/ccdesk/snapshots/" + hash_path(cwd);
}

bool App::snapshots_enabled(const std::string& cwd) {
  if (!store.cfg.value("checkpoints", true) || unsafe_dir(cwd) || !util::is_dir(cwd)) return false;
  auto it = snap_ok.find(cwd);
  if (it != snap_ok.end()) return it->second;
  snapshots_look(cwd);
  auto job = snap_look.extract(cwd);
  return snap_ok[cwd] = job.mapped().get();
}

void App::snapshots_look(const std::string& cwd) {
  if (!store.cfg.value("checkpoints", true) || unsafe_dir(cwd) || snap_ok.count(cwd) || snap_look.count(cwd)) return;
  uint64_t limit = (uint64_t)store.cfg.value("checkpoint_max_mb", 400) << 20;
  snap_look[cwd] = std::async(std::launch::async, [cwd, limit] { return dir_size(cwd, limit) <= limit; });
}

void App::snapshot(const std::string& cwd, const std::string& label, std::function<void(const std::string&)> done) {
  if (!snapshots_enabled(cwd)) {
    if (done) done("");
    return;
  }
  std::string gd = shadow_dir(cwd);
  if (!util::is_dir(gd)) {
    util::mkdirs(gd);
    run_blocking({"git", "init", "-q", "--bare", gd}, util::home());
    util::write_file(gd + "/info/exclude", kExcludes);
    run_blocking({"git", "--git-dir=" + gd, "config", "user.email", "ccdesk@localhost"}, util::home());
    run_blocking({"git", "--git-dir=" + gd, "config", "user.name", "CCDesk checkpoints"}, util::home());
    run_blocking({"git", "--git-dir=" + gd, "config", "core.autocrlf", "false"}, util::home());
  }
  std::string script =
      "export GIT_DIR=\"$1\" GIT_WORK_TREE=\"$2\"; G=git; $G add -A >/dev/null 2>&1; "
      "$G commit -q --allow-empty --no-verify -m \"$3\" >/dev/null 2>&1; $G rev-parse HEAD";
  run_cmd({kSh, "-c", script, "sh", gd, cwd, label}, cwd, [done](int code, const std::string& out, const std::string&) {
    if (done) done(code == 0 ? util::trim(out) : "");
  });
}

void App::before_send(Session* s) {
  if (!s) return;
  size_t idx = s->items.size();
  std::string id = s->id;
  snapshot(s->cwd, "before: " + util::first_line(composers[s].text, 60), [this, id, idx](const std::string& h) {
    Session* ss = find(id);
    if (!ss || h.empty()) return;
    if (ss->snap_base.empty()) ss->snap_base = h;
    if (idx < ss->items.size() && ss->items[idx].kind == ItemKind::User) ss->items[idx].snap = h;
  });
}

void App::restore_snapshot(Session* s, const std::string& target, bool is_redo, std::function<void(bool)> done) {
  if (!s || target.empty()) return;
  std::string gd = shadow_dir(s->cwd);
  std::string id = s->id;
  // delete files that didn't exist at the target, then check its versions out
  std::string script =
      "export GIT_DIR=\"$1\" GIT_WORK_TREE=\"$2\"; G=git; $G add -A >/dev/null 2>&1; "
      "$G commit -q --allow-empty --no-verify -m 'before undo' >/dev/null 2>&1; NOW=$($G rev-parse HEAD); "
      "$G diff --name-only --diff-filter=A $3 $NOW | while IFS= read -r f; do rm -f -- \"$2/$f\"; done; "
      "$G checkout $3 -- . 2>/dev/null; echo $NOW";
  run_cmd({kSh, "-c", script, "sh", gd, s->cwd, target}, s->cwd,
          [this, id, is_redo, done](int code, const std::string& out, const std::string& err) {
            Session* ss = find(id);
            if (!ss) return;
            if (code != 0) {
              toast("Undo failed: " + util::ellipsize(util::trim(err), 120), bad);
              if (done) done(false);
              return;
            }
            ss->redo_snap = is_redo ? "" : util::trim(out);
            ss->add_note(is_redo ? IC_REDO "  Redid the file changes." : IC_UNDO "  Files restored to that point. Redo is in the Changes tab.");
            if (ss->alive && !is_redo)
              ss->send("(Note from the user's app: the project files were just restored to how they were earlier in "
                       "this conversation. Re-read files before editing them.)",
                       ss->busy ? "next" : "", {}, false, false);
            diff_dirty = true;
            if (done) done(true);
          });
}

void App::edit_message(Session* s, int idx) {
  if (!s || s->busy || idx < 0 || idx >= (int)s->items.size() || s->items[idx].kind != ItemKind::User) return;
  auto& it = s->items[idx];
  if (it.uuid.empty()) return branch_from(s, idx, true);
  std::string t = it.text;
  undo_notes(s, t);
  auto& c = composers[s];
  if (c.editing) c.end_edit();
  c.edit(t, it.images);
  c.replaces = it.uuid;
}

// the whole file is kept as an archived chat first
bool App::rewind(Session* s, const std::string& uuid) {
  size_t idx = 0;
  while (idx < s->items.size() && (s->items[idx].uuid != uuid || s->items[idx].kind != ItemKind::User)) idx++;
  if (uuid.empty() || idx == s->items.size()) return false;
  s->stop();
  Proc::wait_gone(s->id);
  std::string path = store.transcript_path(s->cwd, s->id);
  std::string name = store.chosen_name(path);
  bool talked = false;
  if (auto all = util::read_file(path)) {
    size_t at = std::string::npos;
    std::string custom, generated;  // the title may have been written later than the cut
    for (size_t p = 0; p < all->size();) {
      size_t e = std::min(all->find('\n', p), all->size() - 1) + 1;
      std::string_view line = std::string_view(*all).substr(p, e - p);
      bool user = line.find("\"type\":\"user\"") != line.npos, title = line.find("-title\"") != line.npos && line.size() < 4000;
      if (at == line.npos && (user || line.find("\"queued_command\"") != line.npos) && line.find(uuid) != line.npos) {
        json m = json::parse(line, nullptr, false);
        if (m.is_object()) {
          std::string t = m.value("type", std::string());
          if ((t == "user" && m.value("uuid", std::string()) == uuid) || (t == "attachment" && m["attachment"].is_object() && m["attachment"].value("type", std::string()) == "queued_command")) at = p;
        }
      }
      if (at == line.npos && line.find("\"type\":\"assistant\"") != line.npos) talked = true;
      if (at != line.npos && title) {
        json m = json::parse(line, nullptr, false);
        std::string t = m.is_object() ? m.value("type", std::string()) : "";
        if (t == "custom-title") custom = line;
        if (t == "ai-title") generated = line;
      }
      p = e;
    }
    std::string copy = util::uuid4(), other = store.transcript_path(s->cwd, copy);
    if (at == std::string::npos || !util::write_file(other, util::replace_all(*all, s->id, copy))) {
      toast(at == std::string::npos ? "That message isn't in the chat's file, so the chat can't go back to it. Branch works." : "Couldn't keep a copy of the chat, so nothing was changed", bad);
      start(s);
      return false;
    }
    bool ok = true;
    std::error_code ec;
    if (talked) ok = util::write_file(path, all->substr(0, at) + custom + generated);
    else ok = fs::remove(fs::path((const char8_t*)path.c_str()), ec);
    if (!ok) {
      toast("Couldn't change the chat's file, so nothing was changed", bad);
      start(s);
      return false;
    }
    auto m = store.session_meta(s->id);
    m.archived = true, m.pinned = m.handoff = m.remote = false, m.plan = json();
    store.meta[copy] = m;
    save_config();
  }
  s->cut(idx);
  s->has_history = talked;
  s->fork_from.clear(), s->fork_at.clear();
  if (!talked) s->title = s->title_pending = name;
  s->add_note(IC_PENCIL "  Went back to before the message you changed. The earlier version is in the chat list under “archived”.");
  start(s);
  return true;
}

void App::branch_from(Session* s, int item_idx, bool edit_prompt) {
  if (!s || item_idx < 0 || item_idx >= (int)s->items.size()) return;
  int from = edit_prompt ? item_idx - 1 : item_idx;
  std::string at;
  for (int i = from; i >= 0 && at.empty(); i--)
    if (!s->items[i].uuid.empty() && s->items[i].kind != ItemKind::Note) at = s->items[i].uuid;
  std::string prompt = edit_prompt ? s->items[item_idx].text : "";
  if (edit_prompt && !s->items[item_idx].snap.empty()) restore_snapshot(s, s->items[item_idx].snap, false);
  auto n = std::make_unique<Session>();
  n->id = util::uuid4();
  n->cwd = s->cwd;
  n->account = s->account;
  n->model = s->model;
  n->effort = s->effort;
  n->perm_mode = s->perm_mode;
  n->title = (edit_prompt ? "Edited: " : "Branch: ") + util::ellipsize(s->title, 40);
  if (!at.empty() && s->has_history | util::exists(store.transcript_path(s->cwd, s->id))) {
    n->fork_from = s->id;
    n->fork_at = at;
    n->load_history(store.transcript_path(s->cwd, s->id));
    int keep = edit_prompt ? item_idx : item_idx + 1;
    if ((int)n->items.size() > keep) n->items.resize(keep);
  }
  n->add_note(std::string(IC_BRANCH "  Branched from “") + util::ellipsize(s->title, 40) + "”. The original is untouched.");
  if (s->last_ctx > 100000)
    n->add_note(IC_BOLT "  This branch carries the whole " + std::to_string((int)(s->last_ctx / 1000)) +
                "k-token conversation, re-read on every step. For a new direction, Fresh (handoff) starts near 40k.");
  Session* raw = n.get();
  sessions.push_back(std::move(n));
  select(raw);
  start(raw);
  if (edit_prompt) {
    composers[raw].text = prompt;
    composers[raw].focus = true;
  }
}

void App::refresh_diff(Session* s) {
  if (!s || s->snap_base.empty() || diff_busy) return;
  diff_busy = true;
  diff_dirty = false;
  std::string gd = shadow_dir(s->cwd);
  std::string id = s->id;
  std::string script = "export GIT_DIR=\"$1\" GIT_WORK_TREE=\"$2\"; G=git; $G add -A >/dev/null 2>&1; $G diff --cached --numstat $3";
  run_cmd({kSh, "-c", script, "sh", gd, s->cwd, s->snap_base}, s->cwd,
          [this, id](int code, const std::string& out, const std::string&) {
            diff_busy = false;
            Session* ss = find(id);
            if (!ss) return;
            auto& v = diffs[ss];
            v.clear();
            if (code != 0) return;
            for (auto& l : util::split(out, '\n')) {
              auto parts = util::split(l, '\t');
              if (parts.size() < 3) continue;
              FileDiff d;
              d.add = parts[0] == "-" ? -1 : atoi(parts[0].c_str());
              d.del = parts[1] == "-" ? -1 : atoi(parts[1].c_str());
              d.path = parts[2];
              v.push_back(d);
            }
            diff_time[ss] = util::now();
          });
}

void App::load_file_diff(Session* s, const std::string& path) {
  std::string gd = shadow_dir(s->cwd);
  std::string script = "export GIT_DIR=\"$1\" GIT_WORK_TREE=\"$2\"; G=git; $G diff --cached $3 -- \"$4\"";
  std::string id = s->id;
  run_cmd({kSh, "-c", script, "sh", gd, s->cwd, s->snap_base, path}, s->cwd,
          [this, id, path](int, const std::string& out, const std::string&) {
            Session* ss = find(id);
            if (!ss) return;
            for (auto& d : diffs[ss])
              if (d.path == path) {
                d.diff = out;
                d.loaded = true;
              }
          });
}

void App::revert_file(Session* s, const std::string& path) {
  std::string gd = shadow_dir(s->cwd);
  std::string script =
      "export GIT_DIR=\"$1\" GIT_WORK_TREE=\"$2\"; G=git; if $G cat-file -e \"$3:$4\" 2>/dev/null; then $G checkout $3 -- \"$4\"; "
      "else rm -f -- \"$2/$4\"; fi";
  std::string id = s->id;
  run_cmd({kSh, "-c", script, "sh", gd, s->cwd, s->snap_base, path}, s->cwd,
          [this, id, path](int code, const std::string&, const std::string& err) {
            Session* ss = find(id);
            if (!ss) return;
            if (code == 0) {
              toast("Reverted " + path, ok);
              if (ss->alive)
                ss->send("(Note from the user's app: the user reverted your changes to `" + path +
                             "`. Re-read it before editing it again.)",
                         ss->busy ? "next" : "", {}, false, false);
            } else {
              toast("Couldn't revert: " + util::ellipsize(err, 100), bad);
            }
            refresh_diff(ss);
          });
}

GitCfg App::git_cfg(Session* s) {
  GitCfg g;
  json glob = store.cfg.value("git", json::object());
  g.mode = glob.value("mode", std::string("off"));
  g.auto_init = glob.value("auto_init", true);
  g.github = glob.value("github", false);
  g.private_repo = glob.value("private", true);
  g.ai_messages = glob.value("ai_messages", false);
  std::string proj = s ? s->cwd : project;
  json pm = store.cfg.value("project_meta", json::object()).value(proj, json::object());
  if (pm.contains("git_mode") && pm["git_mode"] != "inherit") g.mode = pm["git_mode"];
  if (pm.contains("github")) g.github = pm["github"];
  if (s) {
    auto& m = store.session_meta(s->id);
    if (!m.git_mode.empty() && m.git_mode != "inherit") g.mode = m.git_mode;
  }
  return g;
}

void App::refresh_git(const std::string& cwd) {
  auto& gi = git_info[cwd];
  if (gi.loading) return;
  gi.loading = true;
  gi.checked = util::now();
  std::string script =
      "git rev-parse --show-toplevel 2>/dev/null || exit 3; echo '@@'; git status --porcelain=v1 -b; echo '@@'; "
      "{ r=$(git rev-parse --abbrev-ref '@{upstream}' 2>/dev/null); r=${r%%/*}; git remote get-url \"${r:-origin}\" 2>/dev/null || git remote get-url origin 2>/dev/null; }; echo '@@'; git log -1 --format='%h %s (%cr)' 2>/dev/null; echo '@@'; "
      "git rev-parse --git-dir --git-common-dir 2>/dev/null";
  run_cmd({kSh, "-c", script}, cwd, [this, cwd](int code, const std::string& out, const std::string&) {
    auto& gi = git_info[cwd];
    gi.loading = false;
    gi.known = true;
    gi.is_repo = code == 0;
    gi.files.clear();
    if (!gi.is_repo) return;
    auto parts = util::split(out, '@');
    std::vector<std::string> sec;
    std::string cur;
    for (auto& l : util::split(out, '\n')) {
      if (l == "@@") {
        sec.push_back(cur);
        cur.clear();
      } else {
        cur += l + "\n";
      }
    }
    sec.push_back(cur);
    if (sec.size() < 5) return;
    gi.root = util::trim(sec[0]);
    for (auto& l : util::split(sec[1], '\n')) {
      if (l.starts_with("## ")) {
        std::string b = l.substr(3);
        gi.ahead = gi.behind = 0;
        auto br = b.find('[');
        if (br != std::string::npos) {
          std::string info = b.substr(br);
          auto a = info.find("ahead "), bh = info.find("behind ");
          if (a != std::string::npos) gi.ahead = atoi(info.c_str() + a + 6);
          if (bh != std::string::npos) gi.behind = atoi(info.c_str() + bh + 7);
          b = b.substr(0, br);
        }
        auto dots = b.find("...");
        gi.upstream = dots != std::string::npos;
        gi.branch = util::trim(dots != std::string::npos ? b.substr(0, dots) : b);
        if (gi.branch.starts_with("No commits yet on ")) gi.branch = gi.branch.substr(18);
      } else if (l.size() > 3) {
        gi.files.push_back({l.substr(0, 2), l.substr(3)});
      }
    }
    gi.remote = util::trim(sec[2]);
    gi.last = util::trim(sec[3]);
    auto dirs = util::split(util::trim(sec[4]), '\n');
    gi.worktree = dirs.size() == 2 && util::trim(dirs[0]) != util::trim(dirs[1]);
  });
}

void App::ensure_repo(const std::string& cwd, std::function<void(bool)> done) {
  auto& gi = git_info[cwd];
  if (gi.is_repo) {
    done(true);
    return;
  }
  if (unsafe_dir(cwd)) {
    done(false);
    return;
  }
  if (!util::exists(cwd + "/.gitignore")) util::write_file(cwd + "/.gitignore", kGitignore);
  run_cmd({"git", "init", "-q", "-b", "main"}, cwd, [this, cwd, done](int code, const std::string&, const std::string&) {
    if (code == 0) toast("Created a git repository in " + util::tilde(cwd), ok);
    git_info[cwd].is_repo = code == 0;
    refresh_git(cwd);
    done(code == 0);
  });
}

void App::git_commit(const std::string& cwd, const std::string& message, bool push, bool quiet,
                     std::function<void(bool)> done) {
  // stage everything but secrets; retry while another git holds the lock
  std::string script =
      "what() { git -c core.quotepath=false diff --cached --name-status --no-renames | awk -F'\\t' '"
      "{ v = $1 == \"A\" ? \"Add\" : $1 == \"D\" ? \"Delete\" : \"Update\"; verb = NR == 1 || verb == v ? v : \"Update\"; "
      "c = split($2, p, \"/\"); if (NR <= 4) l = l (NR > 1 ? \", \" : \"\") p[c] } "
      "END { print verb \" \" l (NR > 4 ? \" and \" (NR - 4) \" more\" : \"\") }'; }; "
      "try() { git add -A || return 1; git diff --cached --name-only | while IFS= read -r f; do case \"$(basename \"$f\")\" in "
      ".env|.env.*|*.pem|*.key|id_rsa*|id_ed25519*|credentials.json|.credentials.json|.netrc) "
      "git reset -q -- \"$f\" || exit 1; echo \"SECRET:$f\";; esac; done || return 1; "
      "git diff --cached --quiet && { echo NOTHING; return 0; }; m=$1; [ -n \"$m\" ] || m=$(what); git commit -q -m \"$m\" && echo COMMITTED; }; n=0; "
      "while :; do out=$(try \"$1\" 2>&1); code=$?; [ $code = 0 ] && { printf '%s\\n' \"$out\"; exit 0; }; "
      "case \"$out\" in *.lock*|*'cannot lock ref'*) [ $n -lt 15 ] && { n=$((n + 1)); sleep 1; continue; };; esac; "
      "printf '%s\\n' \"$out\" >&2; exit $code; done";
  run_cmd({kSh, "-c", script, "sh", message}, cwd,
          [this, cwd, push, quiet, done](int code, const std::string& out, const std::string& err) {
            for (auto& l : util::split(out, '\n'))
              if (l.starts_with("SECRET:")) toast("Kept " + l.substr(7) + " out of git (looks like a secret)", warn);
            bool committed = out.find("COMMITTED") != std::string::npos;
            if (code != 0) {
              toast("Commit failed: " + util::ellipsize(util::trim(err), 140), bad);
              if (done) done(false);
              return;
            }
            if (committed && !quiet) toast("Committed", ok);
            refresh_git(cwd);
            if (push && committed) git_push(cwd, quiet, done);
            else if (done) done(committed);
          });
}

void App::git_push(const std::string& cwd, bool quiet, std::function<void(bool)> done) {
  auto& gi = git_info[cwd];
  GitCfg g = git_cfg(nullptr);
  json pm = store.cfg.value("project_meta", json::object()).value(cwd, json::object());
  bool github = pm.value("github", g.github);
  if (gi.remote.empty()) {
    if (!github || util::find_exe("gh").empty()) {
      if (!quiet) toast("No remote to push to. Turn on “Create GitHub repos” or add one.", warn);
      if (done) done(false);
      return;
    }
    std::string name = util::basename(gi.root.empty() ? cwd : gi.root);
    run_cmd({util::find_exe("gh"), "repo", "create", name, g.private_repo ? "--private" : "--public", "--source=.",
             "--remote=origin", "--push"},
            cwd, [this, cwd, name, done](int code, const std::string& out, const std::string& err) {
              if (code == 0) toast("Created github.com repo “" + name + "” and pushed", ok);
              else toast("GitHub repo creation failed: " + util::ellipsize(util::trim(err), 140), bad);
              refresh_git(cwd);
              if (done) done(code == 0);
            });
    return;
  }
  std::vector<std::string> argv = {"git", "push"};
  if (!gi.upstream) argv = {"git", "push", "-u", "origin", "HEAD"};
  run_cmd(argv, cwd, [this, cwd, quiet, done](int code, const std::string&, const std::string& err) {
    if (code == 0 && !quiet) toast("Pushed", ok);
    if (code != 0) toast("Push failed: " + util::ellipsize(util::trim(err), 140), bad);
    refresh_git(cwd);
    if (done) done(code == 0);
  });
}

void App::suggest_commit_message(Session* s, const std::string& cwd, std::function<void(const std::string&)> done) {
  std::string diff_cmd = "git add -A >/dev/null 2>&1; git diff --cached --stat; git diff --cached | head -c 24000";
  int acct0 = s ? s->account : acc.active;
  run_cmd({kSh, "-c", diff_cmd}, cwd, [this, acct0, cwd, done](int, const std::string& diff, const std::string&) {
    if (util::trim(diff).empty()) {
      done("");
      return;
    }
    if (!store.cfg.value("ai_commit_msg", true)) {
      std::vector<std::string> names;
      for (auto& l : util::split(diff, '\n')) {
        auto bar = l.find(" | ");
        if (bar != std::string::npos) names.push_back(util::basename(util::trim(l.substr(0, bar))));
        if (l.rfind("diff --git", 0) == 0) break;
      }
      std::string m = "Update " + std::to_string(names.size()) + (names.size() == 1 ? " file" : " files");
      for (size_t i = 0; i < names.size() && i < 5; i++) m += (i ? ", " : ": ") + names[i];
      done(m);
      return;
    }
    std::string prompt =
        "Write a git commit message for this diff: a short imperative subject line (max 60 chars), a blank line, then "
        "1-4 short bullet points if useful. Output only the message.\n\n" + diff;
    int acct = acct0;
    run_job("commit-msg", {claude, "-p", "--model", store.cfg.value("commit_model", std::string("haiku")), "--effort", "low", "--tools", "", "--strict-mcp-config",
                           "--no-session-persistence", "--output-format", "json", prompt},
            acct, cwd, [done](bool ok, const std::string& out) {
              std::string msg;
              try {
                auto p = out.rfind("{\"type\":\"result\"");
                json j = json::parse(p == std::string::npos ? util::trim(out) : out.substr(p));
                msg = util::trim(j.value("result", std::string()));
                if (msg.starts_with("```")) msg = util::trim(msg.substr(msg.find('\n') + 1));
                if (msg.ends_with("```")) msg = util::trim(msg.substr(0, msg.size() - 3));
              } catch (...) {
              }
              done(ok ? msg : "");
            });
  });
}

void App::git_after_turn(Session* s) {
  GitCfg g = git_cfg(s);
  if (g.mode == "off" || !s || unsafe_dir(s->cwd)) return;
  std::string cwd = s->cwd, id = s->id;
  auto go = [this, cwd, id, g](bool repo) {
    if (!repo) return;
    bool push = g.mode == "push";
    if (g.ai_messages) {
      suggest_commit_message(find(id), cwd, [this, cwd, push](const std::string& m) { git_commit(cwd, m, push, true, nullptr); });
    } else {
      git_commit(cwd, "", push, true, nullptr);
    }
  };
  auto& gi = git_info[cwd];
  if (!gi.is_repo && g.auto_init) {
    run_cmd({"git", "rev-parse", "--show-toplevel"}, cwd, [this, cwd, go](int code, const std::string&, const std::string&) {
      if (code == 0) {
        git_info[cwd].is_repo = true;
        refresh_git(cwd);
        go(true);
      } else {
        ensure_repo(cwd, go);
      }
    });
  } else {
    go(gi.is_repo);
  }
}

void App::new_worktree_session(const std::string& repo_dir, const std::string& name_in, const std::string& prompt,
                               std::function<void(Session*)> done, const std::string& title, std::function<void()> fail, const std::string& card) {
  std::string name;
  for (char c : util::lower(util::trim(name_in))) name += isalnum((unsigned char)c) || c == '-' ? c : '-';
  if (name.empty()) name = "task-" + util::fmt_date(util::now(), "%H%M%S");
  std::string root = git_info[repo_dir].root.empty() ? repo_dir : git_info[repo_dir].root;
  std::string dir = util::dirname(root) + "/" + util::basename(root) + "-worktrees/" + name;
  util::mkdirs(util::dirname(dir));
  run_cmd({"git", "worktree", "add", "-b", "ccdesk/" + name, dir}, root,
          [this, dir, name, root, prompt, done, title, fail, card](int code, const std::string&, const std::string& err) {
            if (code != 0) {
              toast("Couldn't create the worktree: " + util::ellipsize(util::trim(err), 140), bad);
              if (fail) fail();
              return;
            }
            if (!title.empty()) next_name = title, next_behind = true, next_card = card;
            Session* s = new_session(dir, prompt);
            if (!s) return;
            if (title.empty()) s->title = "Parallel: " + name;
            worktree_setup(s, root);
            s->add_note(std::string(IC_BRANCH "  Working in its own copy of the repo on branch ccdesk/") + name +
                        ". Merge it back from the Changes tab when it's done.");
            if (done) done(s);
          });
}

void App::merge_worktree(Session* s) {
  auto& gi = git_info[s->cwd];
  if (!gi.worktree) return;
  std::string branch = gi.branch;
  // main checkout = parent of the common .git dir
  run_cmd({"git", "rev-parse", "--path-format=absolute", "--git-common-dir"}, s->cwd,
          [this, branch, id = s->id](int code, const std::string& out, const std::string&) {
            if (code != 0) return;
            std::string main_dir = util::dirname(util::trim(out));
            Session* ss = find(id);
            if (!ss) return;
            git_commit(ss->cwd, "", false, true, [this, main_dir, branch](bool) {
              run_cmd({"git", "merge", "--no-ff", "-m", "Merge " + branch, branch}, main_dir,
                      [this, main_dir, branch](int code, const std::string&, const std::string& err) {
                        if (code == 0) toast("Merged " + branch + " into " + util::basename(main_dir), ok);
                        else toast("Merge needs attention: " + util::ellipsize(util::trim(err), 140), warn);
                        refresh_git(main_dir);
                      });
            });
          });
}

void App::draw_changes_tab(Session* s, float w) {
  float ts = text_size();
  auto& gi = git_info[s->cwd];
  if (gi.checked == 0 || (util::now() - gi.checked > 6 && !gi.loading)) refresh_git(s->cwd);
  if (!s->snap_base.empty() && (diff_dirty || diffs.find(s) == diffs.end() || util::now() - diff_time[s] > 5) &&
      !s->busy)
    refresh_diff(s);

  const float W = w;
  ui::box_begin("git", W);
  w = ImGui::GetContentRegionAvail().x;
  ui::box_title(IC_BRANCH, ui::tint(1), "Git", gi.is_repo ? gi.branch.c_str() : "", text);
  GitCfg g = git_cfg(s);
  bool known = gi.checked > 0 && !(gi.loading && !gi.known);
  if (!gi.is_repo) {
    ui::text(!known ? "Checking…" : "Not a git repository.", F.ui, ts * 0.82f, dim);
    if (known && ui::button(IC_PLUS "  Create repository", ImVec2(-1, 0), false, !unsafe_dir(s->cwd)))
      ensure_repo(s->cwd, [](bool) {});
  } else {
    if (gi.ahead) ui::text((std::string(IC_ARROW_UP "  ") + std::to_string(gi.ahead) + (gi.ahead == 1 ? " commit" : " commits") + " not pushed yet").c_str(), F.ui, ts * 0.8f, warn);
    if (gi.behind) ui::text((std::string(IC_ARROW_DOWN "  ") + std::to_string(gi.behind) + (gi.behind == 1 ? " commit" : " commits") + " to pull").c_str(), F.ui, ts * 0.8f, warn);
    auto fit = [&](std::string t, float size) {
      if (ui::text_w(t.c_str(), F.ui, size) <= w) return t;
      while (t.size() > 8 && ui::text_w((t + "…").c_str(), F.ui, size) > w) t = t.substr(0, util::utf8_len(t, t.size() - 1));
      return t + "…";
    };
    if (!gi.remote.empty()) {
      std::string r = gi.remote;  // git@github.com:a/b.git -> github.com/a/b
      if (auto p = r.find("://"); p != std::string::npos) r = r.substr(p + 3);
      if (auto p = r.find('@'); p != std::string::npos && p < r.find('/')) r = r.substr(p + 1);
      if (auto p = r.find(':'); p != std::string::npos && p < r.find('/')) r[p] = '/';
      if (util::ends_with(r, ".git")) r.resize(r.size() - 4);
      bool gh = r.starts_with("github.com/");
      ui::text(fit(std::string(gh ? IC_GITHUB : IC_EXTERNAL) + "  " + (gh ? r.substr(11) : r), ts * 0.8f).c_str(), F.ui, ts * 0.8f, theme::link);
      if (ImGui::IsItemHovered()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ui::tooltip(("Open " + r).c_str());
      }
      if (ImGui::IsItemClicked()) util::open_url("https://" + r);
    }
    if (!gi.last.empty()) {  // "0eb8013b Subject (8 days ago)"
      auto a = gi.last.find(' '), b = gi.last.rfind(" (");
      bool ok_ = a != std::string::npos && b != std::string::npos && b > a;
      ui::text(ok_ ? ("Last commit " + gi.last.substr(b + 2, gi.last.size() - b - 3)).c_str() : "Last commit", F.ui, ts * 0.78f, dim);
      if (ImGui::IsItemHovered()) ui::tooltip(gi.last.c_str());
      ui::text(fit(ok_ ? gi.last.substr(a + 1, b - a - 1) : gi.last, ts * 0.76f).c_str(), F.ui, ts * 0.76f, faint);
      if (ImGui::IsItemHovered()) ui::tooltip(gi.last.c_str());
    }
    ui::text((std::to_string(gi.files.size()) + " uncommitted file" + (gi.files.size() == 1 ? "" : "s")).c_str(), F.ui,
             ts * 0.8f, gi.files.empty() ? dim : warn);
    if (gi.files.size() > 500)
      ui::info("So many are almost always files that programs made (results, exports), not your work. Leave auto-git off here and commit only the "
               "files that matter; Claude can pick them.");
    if (!gi.files.empty() && ImGui::TreeNode("Files")) {
      size_t shown = 0;
      for (auto& [st, f] : gi.files) {
        if (++shown > 200) break;
        ui::text((st + "  " + f).c_str(), F.mono, ts * 0.76f, dim);
      }
      if (gi.files.size() > 200) ui::text(("and " + std::to_string(gi.files.size() - 200) + " more").c_str(), F.ui, ts * 0.76f, faint);
      ImGui::TreePop();
    }
    static std::map<const Session*, std::string> msgs;
    std::string& m = msgs[s];
    ui::input_area("##cm", "Commit message", &m, ImVec2(-1, S(64)));
    float bw = (w - S(8)) / 3;
    static bool suggesting = false;
    if (ui::button(suggesting ? IC_SPINNER " …" : IC_MAGIC " Write", ImVec2(bw, 0), false, !suggesting && !gi.files.empty())) {
      suggesting = true;
      std::string sid = s->id;
      suggest_commit_message(s, s->cwd, [this, sid](const std::string& msg) {
        suggesting = false;
        if (Session* ss = find(sid)) msgs[ss] = msg.empty() ? msgs[ss] : msg;
      });
    }
    if (ImGui::IsItemHovered()) ui::tooltip("Have Haiku write the commit message from the diff (cheap)");
    ImGui::SameLine(0, S(4));
    if (ui::button(IC_CHECK " Commit", ImVec2(bw, 0), true, !gi.files.empty() && !util::trim(m).empty())) {
      git_commit(s->cwd, util::trim(m), false, false, nullptr);
      m.clear();
    }
    ImGui::SameLine(0, S(4));
    if (ui::button(IC_UPLOAD " Push", ImVec2(bw, 0))) git_push(s->cwd, false, nullptr);
    bool gh = !util::find_exe("gh").empty();
    if (ui::button(IC_DOWNLOAD "  Pull", ImVec2(gh ? bw : -1, 0))) {
      std::string cwd = s->cwd;
      run_cmd({"git", "pull", "--ff-only"}, cwd, [this, cwd](int code, const std::string&, const std::string& err) {
        toast(code == 0 ? "Pulled" : "Pull failed: " + util::ellipsize(util::trim(err), 120), code == 0 ? ok : bad);
        refresh_git(cwd);
      });
    }
    if (gh) {
      ImGui::SameLine(0, S(4));
      if (ui::button(IC_GITHUB "  Pull req.", ImVec2(bw, 0))) {
        if (s->alive)
          s->send("Open a GitHub pull request for the current branch with `gh pr create`: push the branch if needed, "
                  "write a clear title and a short description of what changed and how it was tested, then give me "
                  "the PR link.",
                  s->busy ? "later" : "");
      }
      if (ImGui::IsItemHovered()) ui::tooltip("Claude opens a pull request for this branch");
      ImGui::SameLine(0, S(4));
      if (ui::button(IC_EXTERNAL "  GitHub", ImVec2(bw, 0))) run_cmd({util::find_exe("gh"), "browse"}, s->cwd, nullptr);
    }
    if (gi.worktree) {
      if (ui::button(IC_MERGE "  Merge this branch back", ImVec2(-1, 0), true)) merge_worktree(s);
    } else {
      static std::string wt;
      ImGui::SetNextItemWidth(w - S(120));
      ui::input_hint("##wt", "Task name", &wt);
      ImGui::SameLine();
      if (ui::button(IC_BRANCH " Parallel", ImVec2(-1, 0))) {
        new_worktree_session(s->cwd, wt);
        wt.clear();
      }
      if (ImGui::IsItemHovered()) ui::tooltip("New session in its own git worktree and branch, so it can work in parallel");
    }
  }
  ui::box_end();
  ui::box_gap();
  ui::box_begin("autogit", W);
  w = ImGui::GetContentRegionAvail().x;
  ui::box_title(IC_MAGIC, ui::tint(2), "Commit by itself", g.mode.c_str(), g.mode == "off" ? faint : ok, "What happens with git when a turn in this chat ends");
  const char* modes[] = {"inherit", "off", "commit", "push"};
  const char* labels[] = {"Default", "Off", "Commit", "+ push"};
  auto& meta = store.session_meta(s->id);
  int cur = 0;
  for (int i = 0; i < 4; i++)
    if (meta.git_mode == modes[i]) cur = i;
  if (ui::segmented("gm", &cur, labels, 4, w)) {
    meta.git_mode = modes[cur];
    save_config();
  }
  ui::box_end();
  ui::box_gap();
  ui::box_begin("changed", W);
  w = ImGui::GetContentRegionAvail().x;
  auto dv = diffs.find(s);
  int adds = 0, dels = 0;
  if (dv != diffs.end())
    for (auto& d : dv->second) adds += std::max(0, d.add), dels += std::max(0, d.del);
  ui::box_title(IC_PENCIL, ui::tint(3), "Changed in this chat", dv != diffs.end() && !dv->second.empty() ? ("+" + std::to_string(adds) + " −" + std::to_string(dels)).c_str() : "", 0,
                "Every message you send saves a checkpoint, so any change can be reviewed and undone. Each of your messages also has \"Undo to here\" when you point at it");
  if (s->snap_base.empty()) {
    if (snapshots_enabled(s->cwd)) {
      ui::text("Nothing yet", F.ui, ts * 0.82f, faint);
    } else {
      ui::text("Checkpoints are off here", F.ui, ts * 0.82f, faint);
      ui::info("Home, temporary or very large folders are skipped.");
    }
  } else {
    auto& v = diffs[s];
    if (v.empty()) ui::text("No files changed yet", F.ui, ts * 0.82f, faint);
    for (auto& d : v) {
      ImGui::PushID(d.path.c_str());
      ImGuiID ok_id = ImGui::GetID("open");
      bool open = ImGui::GetStateStorage()->GetBool(ok_id);
      std::string stat = d.add < 0 ? "binary" : "+" + std::to_string(d.add) + " −" + std::to_string(d.del), dir = util::dirname(d.path);
      if (dir == ".") dir.clear();
      if (ui::row("f", util::basename(d.path).c_str(), {.icon = open ? IC_CHEV_DOWN : IC_FILE_CODE, .col = d.add > 0 && d.del == 0 ? ok : ui::tint(1), .sub = dir.c_str(), .right = stat.c_str(), .right_col = d.add > 0 ? ok : dim, .w = w, .h = dir.empty() ? ts * 2.2f : S(40)}))
        ImGui::GetStateStorage()->SetBool(ok_id, open = !open);
      if (ImGui::IsItemHovered()) ui::tooltip((d.path + "\nClick to see what changed").c_str());
      if (open) {
        if (!d.loaded && !d.loading) {
          d.loading = true;
          load_file_diff(s, d.path);
        }
        if (d.loaded) {
          static std::map<std::string, std::shared_ptr<void>> caches;
          md::code_block(util::ellipsize(d.diff, 40000), "diff", ImGui::GetContentRegionAvail().x, caches[s->id + d.path],
                         (int)std::hash<std::string>{}(d.diff));
        }
        if (ui::ghost_button(IC_UNDO "  Revert this file")) revert_file(s, d.path);
        ImGui::SameLine();
        if (ui::ghost_button(IC_EXTERNAL "  Open in editor")) open_in_editor(s->cwd + "/" + d.path, 0);
      }
      ImGui::PopID();
    }
    if (!v.empty() && ui::button(IC_EXPAND "  See them all in a big window", ImVec2(w, 0))) show_diff_window = true;
    float bw = (w - S(8)) / 2;
    if (ui::button(IC_UNDO "  Undo all", ImVec2(bw, 0), false, !v.empty())) restore_snapshot(s, s->snap_base, false);
    ImGui::SameLine(0, S(8));
    if (ui::button(IC_REDO "  Redo", ImVec2(bw, 0), false, !s->redo_snap.empty())) restore_snapshot(s, s->redo_snap, true);
  }
  ui::box_end();
  ui::box_gap();
  draw_problems(s, W);
}
