#pragma once
#ifdef _WIN32
#include <string>
#include <vector>
namespace plat {
std::wstring wide(const std::string& s);
std::string utf8(const wchar_t* w, int len);
std::string git_sh();  // runs every "/bin/sh -c" script
bool command_line(const std::vector<std::string>& argv, std::wstring& exe, std::wstring& line);
// Git Bash drops empty arguments and expands * and ~
void sh_through_env(std::vector<std::string>& argv, std::vector<std::string>& env);
std::wstring env_block(const std::vector<std::string>& extra);  // "K=V" adds, "K=" removes
}  // namespace plat
#endif
