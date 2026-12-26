#pragma once
#include "app.h"

namespace sui {
void page_begin(App& app, float w);
void page_end();
void group(const char* title = "", const char* tip = nullptr, const char* icon = nullptr, ImU32 col = 0);
void end_group();
// true: draw one control, control_w wide
bool row(const char* label, const char* tip, float control_w, const char* words = nullptr);
void row_end();
// true: draw it, then block_end()
bool block(const char* label, const char* tip = nullptr, const char* words = nullptr);
void block_end();
float width();
bool searching();
void touch();
void label_style(ImFont* f, ImU32 col);
bool sw(const char* label, bool* v, const char* tip = nullptr, const char* words = nullptr);
bool flag(const char* label, const char* key, bool def, const char* tip = nullptr, const char* words = nullptr);
bool flag_in(json& obj, const char* label, const char* key, bool def, const char* tip = nullptr, const char* words = nullptr);
bool feature(const char* label, const char* key, const char* tip = nullptr, const char* words = nullptr);
bool pick(const char* label, const char* key, const char* def, const std::vector<std::pair<const char*, const char*>>& opts, const char* tip = nullptr,
          const char* words = nullptr);
bool slider(float* v, float lo, float hi, bool whole, const char* shown);
bool slide(const char* label, const char* key, int def, int lo, int hi, const char* fmt, const char* tip = nullptr, const char* words = nullptr);
bool action(const char* label, const char* button, const char* tip = nullptr, const char* words = nullptr);
void status(const char* label, const std::string& value, ImU32 col = 0, const char* tip = nullptr);
}  // namespace sui

void theme_rows(App& app);
void theme_load(const json& cfg);
void theme_pick(App& app, int pal);
std::vector<std::pair<int, std::string>> theme_list(const json& cfg);
