#pragma once
#include <string>
#include <vector>

namespace ts {
enum class St { None, Installing, Off, Starting, Login, On };
struct Peer { std::string name, ip, os; bool online = false; };
St state();
const std::string& error();
const std::vector<Peer>& peers();
std::string my_ip();
std::string socks();  // where to connect through; "" = directly
void setup();
void login();
void pump(bool want);
void shutdown();
}  // namespace ts
