// The language picker every openhouse app shows (one setting for all of them: src/common/i18n.hpp).
#pragma once

#include <string>

#include "common/i18n.hpp"
#include "imgui.h"

namespace lh::ui {

inline void LanguagePicker() {
  const std::string setting = lh::i18n::Setting();
  const auto langs = lh::i18n::Available();
  std::string current = TR("System");
  for (const auto& [code, name] : langs) if (code == setting) current = name;
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12);
  if (ImGui::BeginCombo(TR("Language"), current.c_str())) {
    if (ImGui::Selectable(TR("System"), setting == "auto")) lh::i18n::SetSetting("auto");
    for (const auto& [code, name] : langs)
      if (ImGui::Selectable(name.c_str(), setting == code)) lh::i18n::SetSetting(code);
    ImGui::EndCombo();
  }
}

}  // namespace lh::ui
