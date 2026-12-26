#pragma once
#include <string>
#include <string_view>
#include <vector>

enum class Tok { Plain, Keyword, Type, String, Number, Comment, Func, Punct, Meta, Added, Removed };

struct TokSpan {
  size_t begin, end;  // byte offsets into the line
  Tok kind;
};

namespace hl {
std::vector<std::vector<TokSpan>> highlight(std::string_view code, const std::string& lang);
std::string normalize_lang(const std::string& lang_or_filename);
}  // namespace hl
