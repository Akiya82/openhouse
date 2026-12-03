// The language picker every openhouse app shows (one setting for all of them: src/common/i18n.hpp).
#pragma once

#include <algorithm>
#include <string>

#include "common/i18n.hpp"
#include "imgui.h"

namespace lh::ui {

// The compact box next to the scale box: the language in use, by its own name. Until one is picked the
// apps follow the system language (English when there's no catalog for it).
inline float LanguageComboWidth() {
  float w = 0;
  for (const auto& [code, name] : lh::i18n::Available()) w = std::max(w, ImGui::CalcTextSize(name.c_str()).x);
  const ImGuiStyle& st = ImGui::GetStyle();
  return w + st.FramePadding.x * 2 + ImGui::GetFrameHeight() + st.ItemInnerSpacing.x;
}

inline void LanguageCombo(const char* id = "##language") {
  const std::string active = lh::i18n::Language();
  std::string current = "English";
  for (const auto& [code, name] : lh::i18n::Available()) if (code == active) current = name;
  ImGui::SetNextItemWidth(LanguageComboWidth());
  if (ImGui::BeginCombo(id, current.c_str(), ImGuiComboFlags_HeightLarge)) {
    for (const auto& [code, name] : lh::i18n::Available())
      if (ImGui::Selectable(name.c_str(), code == active) && code != active) lh::i18n::SetSetting(code);
    ImGui::EndCombo();
  }
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("Language"));
}

// With a label, for pages without the top bar (the overlay in VR).
inline void LanguagePicker() {
  LanguageCombo("##languagepage");
  ImGui::SameLine();
  ImGui::TextUnformatted(TR("Language"));
}

}  // namespace lh::ui
