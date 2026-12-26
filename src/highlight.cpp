#include "highlight.h"

#include <cctype>
#include <unordered_set>

#include "util.h"

namespace hl {
namespace {
struct LangDef {
  std::unordered_set<std::string_view> kw, types;
  const char* line_comment = nullptr;
  const char* line_comment2 = nullptr;
  bool block_c = false;
  bool hash_meta = false;
  bool triple = false;
  bool backtick = false;
};

const LangDef& def(const std::string& l) {
  static const LangDef cpp{{"if", "else", "for", "while", "do", "switch", "case", "default", "break", "continue",
                            "return", "goto", "struct", "class", "union", "enum", "namespace", "using", "typedef",
                            "template", "typename", "public", "private", "protected", "virtual", "override",
                            "final", "static", "const", "constexpr", "consteval", "inline", "extern", "volatile",
                            "mutable", "explicit", "friend", "operator", "new", "delete", "this", "true", "false",
                            "nullptr", "NULL", "sizeof", "alignof", "decltype", "noexcept", "throw", "try", "catch",
                            "static_cast", "dynamic_cast", "reinterpret_cast", "const_cast", "co_await", "co_return",
                            "concept", "requires", "auto", "register"},
                           {"void", "bool", "char", "short", "int", "long", "float", "double", "signed", "unsigned",
                            "size_t", "int8_t", "int16_t", "int32_t", "int64_t", "uint8_t", "uint16_t", "uint32_t",
                            "uint64_t", "std", "string", "vector", "map", "wchar_t", "ssize_t"},
                           "//", nullptr, true, true};
  static const LangDef py{{"def", "class", "if", "elif", "else", "for", "while", "return", "import", "from", "as",
                           "with", "try", "except", "finally", "raise", "pass", "break", "continue", "lambda",
                           "yield", "global", "nonlocal", "in", "is", "not", "and", "or", "None", "True", "False",
                           "async", "await", "del", "assert", "match", "case", "self"},
                          {"int", "str", "float", "bool", "list", "dict", "set", "tuple", "bytes", "object"},
                          "#", nullptr, false, false, true};
  static const LangDef js{{"function", "return", "if", "else", "for", "while", "do", "switch", "case", "default",
                           "break", "continue", "var", "let", "const", "new", "delete", "typeof", "instanceof",
                           "in", "of", "class", "extends", "super", "this", "import", "export", "from", "as",
                           "async", "await", "yield", "try", "catch", "finally", "throw", "true", "false", "null",
                           "undefined", "interface", "type", "enum", "implements", "readonly", "public", "private",
                           "protected", "static", "declare", "namespace", "keyof", "satisfies"},
                          {"string", "number", "boolean", "any", "unknown", "never", "void", "object", "Promise",
                           "Array", "Record", "Map", "Set"},
                          "//", nullptr, true, false, false, true};
  static const LangDef rust{{"fn", "let", "mut", "if", "else", "for", "while", "loop", "match", "return", "struct",
                             "enum", "impl", "trait", "pub", "use", "mod", "crate", "self", "Self", "super", "as",
                             "in", "where", "move", "ref", "static", "const", "unsafe", "async", "await", "dyn",
                             "true", "false", "break", "continue", "type", "extern"},
                            {"i8", "i16", "i32", "i64", "i128", "isize", "u8", "u16", "u32", "u64", "u128", "usize",
                             "f32", "f64", "bool", "char", "str", "String", "Vec", "Option", "Result", "Box"},
                            "//", nullptr, true};
  static const LangDef go{{"func", "package", "import", "var", "const", "type", "struct", "interface", "map",
                           "chan", "if", "else", "for", "range", "switch", "case", "default", "return", "break",
                           "continue", "go", "defer", "select", "fallthrough", "goto", "nil", "true", "false"},
                          {"int", "int8", "int16", "int32", "int64", "uint", "uint8", "uint16", "uint32", "uint64",
                           "float32", "float64", "string", "bool", "byte", "rune", "error", "any"},
                          "//", nullptr, true};
  static const LangDef sh{{"if", "then", "else", "elif", "fi", "for", "while", "until", "do", "done", "case", "esac",
                           "in", "function", "return", "exit", "export", "local", "readonly", "set", "unset",
                           "source", "echo", "cd", "sudo", "doas", "emerge", "git", "make", "true", "false"},
                          {},
                          "#"};
  static const LangDef java{{"public", "private", "protected", "class", "interface", "extends", "implements",
                             "static", "final", "void", "return", "if", "else", "for", "while", "do", "switch",
                             "case", "default", "break", "continue", "new", "this", "super", "import", "package",
                             "try", "catch", "finally", "throw", "throws", "true", "false", "null", "abstract",
                             "synchronized", "var", "record", "enum", "instanceof", "override", "fun", "val", "when",
                             "object", "data"},
                            {"int", "long", "short", "byte", "char", "float", "double", "boolean", "String",
                             "Integer", "List", "Map", "Object"},
                            "//", nullptr, true};
  static const LangDef lua{{"function", "local", "if", "then", "else", "elseif", "end", "for", "while", "do",
                            "repeat", "until", "return", "break", "in", "and", "or", "not", "nil", "true", "false"},
                           {},
                           "--"};
  static const LangDef sql{{"select", "from", "where", "insert", "into", "values", "update", "set", "delete",
                            "create", "table", "drop", "alter", "join", "left", "right", "inner", "outer", "on",
                            "group", "by", "order", "having", "limit", "as", "and", "or", "not", "null", "is",
                            "SELECT", "FROM", "WHERE", "INSERT", "INTO", "VALUES", "UPDATE", "SET", "DELETE",
                            "CREATE", "TABLE", "JOIN", "ON", "GROUP", "BY", "ORDER", "AS", "AND", "OR", "NOT",
                            "NULL", "LIMIT"},
                           {},
                           "--"};
  static const LangDef json_def{{"true", "false", "null"}, {}, nullptr};
  static const LangDef plain{{}, {}, nullptr};
  static const LangDef conf{{"true", "false", "yes", "no", "on", "off"}, {}, "#", ";"};
  if (l == "cpp" || l == "c" || l == "glsl" || l == "cuda" || l == "objc") return cpp;
  if (l == "python") return py;
  if (l == "js" || l == "ts") return js;
  if (l == "rust") return rust;
  if (l == "go") return go;
  if (l == "sh") return sh;
  if (l == "java" || l == "kotlin" || l == "csharp" || l == "dart" || l == "swift") return java;
  if (l == "lua") return lua;
  if (l == "sql") return sql;
  if (l == "json") return json_def;
  if (l == "conf" || l == "toml" || l == "yaml" || l == "ini" || l == "nix" || l == "make") return conf;
  return plain;
}

bool ident_start(char c) { return isalpha((unsigned char)c) || c == '_' || c == '$'; }
bool ident_char(char c) { return isalnum((unsigned char)c) || c == '_' || c == '$'; }

}  // namespace

std::string normalize_lang(const std::string& in) {
  std::string l = util::lower(in);
  auto dot = l.rfind('.');
  if (dot != std::string::npos) l = l.substr(dot + 1);
  static const std::pair<const char*, const char*> map[] = {
      {"c++", "cpp"},  {"cc", "cpp"},     {"cxx", "cpp"},    {"hpp", "cpp"},       {"hh", "cpp"},
      {"h", "c"},      {"py", "python"},  {"python3", "python"}, {"javascript", "js"}, {"jsx", "js"},
      {"mjs", "js"},   {"cjs", "js"},     {"typescript", "ts"}, {"tsx", "ts"},     {"rs", "rust"},
      {"golang", "go"}, {"bash", "sh"},   {"zsh", "sh"},     {"shell", "sh"},      {"console", "sh"},
      {"ebuild", "sh"}, {"eclass", "sh"}, {"kt", "kotlin"},  {"cs", "csharp"},     {"yml", "yaml"},
      {"cfg", "conf"}, {"makefile", "make"}, {"mk", "make"}, {"jsonc", "json"},   {"jsonl", "json"},
      {"frag", "glsl"}, {"vert", "glsl"}, {"diff", "diff"},  {"patch", "diff"}};
  for (auto& [a, b] : map)
    if (l == a) return b;
  return l;
}

std::vector<std::vector<TokSpan>> highlight(std::string_view code, const std::string& lang_in) {
  std::string lang = normalize_lang(lang_in);
  const LangDef& d = def(lang);
  std::vector<std::vector<TokSpan>> out;
  bool in_block = false;
  bool in_triple = false;
  char triple_q = 0;
  size_t ls = 0;
  while (ls <= code.size()) {
    size_t le = code.find('\n', ls);
    if (le == std::string_view::npos) le = code.size();
    std::string_view line = code.substr(ls, le - ls);
    std::vector<TokSpan> spans;
    if (lang == "diff") {
      Tok k = Tok::Plain;
      if (!line.empty()) {
        if (line[0] == '+') k = Tok::Added;
        else if (line[0] == '-') k = Tok::Removed;
        else if (line[0] == '@') k = Tok::Meta;
      }
      spans.push_back({0, line.size(), k});
      out.push_back(std::move(spans));
      if (le == code.size()) break;
      ls = le + 1;
      continue;
    }
    size_t i = 0, n = line.size();
    auto push = [&](size_t a, size_t b, Tok k) {
      if (b > a) spans.push_back({a, b, k});
    };
    if (d.hash_meta) {
      size_t j = 0;
      while (j < n && (line[j] == ' ' || line[j] == '\t')) j++;
      if (j < n && line[j] == '#' && !in_block) {
        push(0, n, Tok::Meta);
        out.push_back(std::move(spans));
        if (le == code.size()) break;
        ls = le + 1;
        continue;
      }
    }
    while (i < n) {
      if (in_block) {
        size_t e = line.find("*/", i);
        size_t end = e == std::string_view::npos ? n : e + 2;
        push(i, end, Tok::Comment);
        if (e != std::string_view::npos) in_block = false;
        i = end;
        continue;
      }
      if (in_triple) {
        std::string q(3, triple_q);
        size_t e = line.find(q, i);
        size_t end = e == std::string_view::npos ? n : e + 3;
        push(i, end, Tok::String);
        if (e != std::string_view::npos) in_triple = false;
        i = end;
        continue;
      }
      char c = line[i];
      if (d.block_c && c == '/' && i + 1 < n && line[i + 1] == '*') {
        in_block = true;
        continue;
      }
      auto starts = [&](const char* p) { return p && line.substr(i).starts_with(p); };
      if (starts(d.line_comment) || starts(d.line_comment2)) {
        push(i, n, Tok::Comment);
        break;
      }
      if (d.triple && (c == '"' || c == '\'') && i + 2 < n && line[i + 1] == c && line[i + 2] == c) {
        in_triple = true;
        triple_q = c;
        push(i, i + 3, Tok::String);
        i += 3;
        continue;
      }
      if (c == '"' || c == '\'' || (c == '`' && (d.backtick || lang == "sh"))) {
        size_t j = i + 1;
        while (j < n && line[j] != c) j += (line[j] == '\\') ? 2 : 1;
        j = j < n ? j + 1 : n;
        Tok k = Tok::String;
        if (lang == "json") {
          size_t m = j;
          while (m < n && line[m] == ' ') m++;
          if (m < n && line[m] == ':') k = Tok::Func;
        }
        push(i, j, k);
        i = j;
        continue;
      }
      if (isdigit((unsigned char)c) || (c == '.' && i + 1 < n && isdigit((unsigned char)line[i + 1]))) {
        size_t j = i + 1;
        while (j < n && (isalnum((unsigned char)line[j]) || line[j] == '.' || line[j] == '_' || line[j] == '\''))
          j++;
        push(i, j, Tok::Number);
        i = j;
        continue;
      }
      if (ident_start(c)) {
        size_t j = i + 1;
        while (j < n && ident_char(line[j])) j++;
        std::string_view w = line.substr(i, j - i);
        Tok k = Tok::Plain;
        if (d.kw.count(w)) k = Tok::Keyword;
        else if (d.types.count(w)) k = Tok::Type;
        else {
          size_t m = j;
          while (m < n && line[m] == ' ') m++;
          if (m < n && line[m] == '(') k = Tok::Func;
          else if (isupper((unsigned char)w[0]) && w.size() > 1 && lang != "sh" && lang != "plain") k = Tok::Type;
        }
        if (lang == "sh" && c == '$') k = Tok::Type;
        push(i, j, k);
        i = j;
        continue;
      }
      if (lang == "sh" && c == '-' && (i == 0 || line[i - 1] == ' ')) {
        size_t j = i + 1;
        while (j < n && (ident_char(line[j]) || line[j] == '-')) j++;
        push(i, j, Tok::Meta);
        i = j;
        continue;
      }
      size_t j = i + 1;
      while (j < n && !ident_start(line[j]) && !isdigit((unsigned char)line[j]) && line[j] != '"' &&
             line[j] != '\'' && line[j] != '/' && line[j] != '#' && line[j] != '-' && line[j] != '`')
        j++;
      push(i, j, ispunct((unsigned char)c) ? Tok::Punct : Tok::Plain);
      i = j;
    }
    out.push_back(std::move(spans));
    if (le == code.size()) break;
    ls = le + 1;
  }
  return out;
}

}  // namespace hl
