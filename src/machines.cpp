#include "app.h"
#include "remote.h"

using namespace theme;

void App::draw_machines(float W, float H) {
  ImGui::BeginChild("##machines", ImVec2(W, H), ImGuiChildFlags_AlwaysUseWindowPadding);
  ui::vscroll_only();
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(28), S(18)));
  float cw = std::min(W - S(56), S(900));
  ImGui::SetCursorPos(ImVec2(std::max(S(28), (W - cw) * 0.5f), S(18)));
  ImGui::BeginGroup();
  ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + cw);
  remote::draw_page(cw);
  ImGui::PopTextWrapPos();
  ImGui::EndGroup();
  ImGui::PopStyleVar();
  ImGui::EndChild();
}
