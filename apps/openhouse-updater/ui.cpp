#include "ui.hpp"
#include "common/i18n.hpp"
#include "common/ui_language.hpp"
#include "common/ui_name_fonts.hpp"
#include "platform/platform.hpp"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>

#ifdef _WIN32
#include <windows.h>
#endif

#include "common/doorman_boards.hpp"
#include "common/dongle_firmware.hpp"
#include "common/radio_image.hpp"
#include "common/ui_theme.hpp"
#include "lh/telemetry.hpp"

namespace openhouse::updater {

namespace {

ImFont* g_title = nullptr;
const ImVec4 kGood = ImGui::ColorConvertU32ToFloat4(lh::ui::kGreen);
const ImVec4 kWarn = ImGui::ColorConvertU32ToFloat4(lh::ui::kYellow);
const ImVec4 kBad = ImGui::ColorConvertU32ToFloat4(lh::ui::kRed);
const ImVec4 kMuted = ImGui::ColorConvertU32ToFloat4(lh::ui::kMutedText);
const ImVec4 kInfo = ImGui::ColorConvertU32ToFloat4(lh::ui::kAccent);

std::string Hex8(uint32_t v) {
  char b[12];
  std::snprintf(b, sizeof b, "%08X", unsigned(v));
  return b;
}
std::string Hex4(int v) {
  char b[8];
  std::snprintf(b, sizeof b, "%04X", unsigned(v));
  return b;
}

bool BigButton(const char* label, float width = 0) { return ImGui::Button(label, ImVec2(width, ImGui::GetFrameHeight() * 1.3f)); }

bool TintButton(const char* label, const ImVec4& c, float width = 0) {
  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(c.x * 0.55f, c.y * 0.55f, c.z * 0.55f, 1));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(c.x * 0.7f, c.y * 0.7f, c.z * 0.7f, 1));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(c.x * 0.45f, c.y * 0.45f, c.z * 0.45f, 1));
  const bool r = BigButton(label, width);
  ImGui::PopStyleColor(3);
  return r;
}

void Dot(const ImVec4& c) {
  const float fs = ImGui::GetFontSize();
  const ImVec2 p = ImGui::GetCursorScreenPos();
  ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + fs * 0.4f, p.y + fs * 0.55f), fs * 0.3f, ImGui::GetColorU32(c), 16);
  ImGui::Dummy(ImVec2(fs * 0.9f, fs));
  ImGui::SameLine();
}

// The package folder an app runs from: its own folder, or the one above (apps/).
fs::path ExeDir() {
#ifdef _WIN32
  wchar_t self[MAX_PATH * 2]{};
  GetModuleFileNameW(nullptr, self, DWORD(std::size(self)));
  return fs::path(self).parent_path();
#else
  std::error_code ec;
  fs::path dir = fs::read_symlink("/proc/self/exe", ec).parent_path();
  return ec ? fs::current_path() : dir;
#endif
}

std::string ReadAll(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

}  // namespace

Ui::Ui(Options options) : options_(std::move(options)), telemetry_(lh::telemetry::PortFromEnvironment()) {
  selected_ = options_.dongle;
  LoadNames();
}

Ui::~Ui() = default;

void Ui::SetUpImGui(float k) {
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;
  static ImFont *bodyBmp = nullptr, *titleBmp = nullptr, *bodyVec = nullptr, *titleVec = nullptr;
  if (io.Fonts->Fonts.empty()) {
    ImFontConfig bmp;
    bmp.OversampleH = bmp.OversampleV = 1;
    bmp.PixelSnapH = true;
    bmp.SizePixels = 13.f;
    bodyBmp = io.Fonts->AddFontDefaultBitmap(&bmp);
    lh::ui::MergeTrackerNameFonts(*io.Fonts);   // other scripts (translations, names)
    bmp.SizePixels = 26.f;
    titleBmp = io.Fonts->AddFontDefaultBitmap(&bmp);
    lh::ui::MergeTrackerNameFonts(*io.Fonts);   // other scripts (translations, names)
    ImFontConfig vec;
    vec.PixelSnapH = true;
    vec.SizePixels = 13.f;
    bodyVec = io.Fonts->AddFontDefaultVector(&vec);
    lh::ui::MergeTrackerNameFonts(*io.Fonts);   // other scripts (translations, names)
    vec.SizePixels = 26.f;
    titleVec = io.Fonts->AddFontDefaultVector(&vec);
    lh::ui::MergeTrackerNameFonts(*io.Fonts);   // other scripts (translations, names)
  }
  const bool integerScale = std::fabs(k - std::round(k)) < 0.01f;
  io.FontDefault = integerScale ? bodyBmp : bodyVec;
  g_title = integerScale ? titleBmp : titleVec;
  ImGui::GetStyle() = ImGuiStyle();
  ImGui::StyleColorsDark();
  ImGuiStyle& style = ImGui::GetStyle();
  style.WindowRounding = 0;
  style.FramePadding = ImVec2(8, 6);
  style.ItemSpacing = ImVec2(10, 8);
  style.WindowPadding = ImVec2(14, 14);
  style.ScaleAllSizes(k);
  style.FontScaleMain = k;
  lh::ui::ApplyTheme(k);
  style.Colors[ImGuiCol_ChildBg] = lh::ui::CardColor();
}

fs::path Ui::PackageFolder(const char* sub) const {
  std::error_code ec;
  const fs::path exe = ExeDir();
  // The package (apps/ inside it, or its root), then the installed copy the installer keeps.
  for (const fs::path& base : {exe, exe.parent_path(), exe / "package"}) {
    const fs::path p = base / "firmwares" / sub;
    if (fs::is_directory(p, ec)) return p;
  }
  return {};
}

bool Ui::Busy() const {
  std::lock_guard lock(*jobMutex_);
  for (const auto& [s, j] : dongleJobs_)
    if (j.state == "holding" || j.state == "writing" || j.state == "restarting") return true;
  for (const auto& [s, jobs] : radioJobs_)
    for (const auto& j : jobs)
      if (j.state == "sending" || j.state == "checking") return true;
  for (const auto& v : views_)
    for (const auto& d : v.devices)
      if (d.update == "sending" || d.update == "checking") return true;
  return false;
}

void Ui::Notify(const std::string& text) {
  if (!notified_.insert(text).second) return;
#ifndef _WIN32
  // Linux, also under Monado: the desktop's notification. (SteamVR's in-headset one comes from the
  // openhouse overlay, which watches the same firmware state.)
  std::string q = "'";
  for (char c : text) q += c == '\'' ? std::string("'\\''") : std::string(1, c);
  q += "'";
  std::system(("notify-send -a openhouse openhouse " + q + " >/dev/null 2>&1 &").c_str());
#else
  (void)text;
#endif
}

void Ui::Poll(double now) {
  now_ = now;
  if (startT_ < 0) startT_ = now;
  manager_.Poll(now);
  telemetry_.Poll(now);
  for (const auto& r : telemetry_.TakeReplies())
    if (!r.ok) std::fprintf(stderr, "openhouse-updater: driver: %s\n", r.error.c_str());
  Refresh(now);
  AdvanceRuns(now);
  if (!options_.device.empty() && now - startT_ > 1) StartAsked(now);
  // --auto: every dongle with something to update starts once the dongles and the driver had a moment to
  // show up (devices that are off wait to be turned on). After that, a device turned on later with an old
  // radio (or a dongle plugged in) starts too, in this window: once each.
  if (options_.automatic && now - startT_ > 2) {
    const bool first = !autoStarted_;
    autoStarted_ = true;
    int devices = 0;
    for (auto& v : views_) {
      const std::string serial = v.state.serial;
      const auto& run = runs_[serial];
      std::vector<int> slots;
      for (const auto& d : v.devices)
        if (d.outdated && d.on && !run.radios.count(d.slot) && autoTried_.insert(serial + "/" + std::to_string(d.slot)).second)
          slots.push_back(d.slot);
      const bool dongle = v.firmwareOld && v.canUpdateHere && autoTried_.insert(serial).second;
      if (first && (dongle || !slots.empty())) {
        for (const auto& d : v.devices) if (d.outdated) autoTried_.insert(serial + "/" + std::to_string(d.slot));
        StartRun(v, false);
        for (const auto& d : v.devices) devices += d.outdated;
        continue;
      }
      if (run.active) { for (int slot : slots) { runs_[serial].radios.insert(slot); StartRadio(v, slot); devices++; } }
      else if (dongle || !slots.empty()) { StartRun(v, false); devices += int(slots.size()); }
      devices += StartOldRepeaters(v);   // a repeater that joined later (once each)
    }
    if (devices) Notify(devices == 1 ? TR("Updating a device's radio firmware") : TR("Updating your devices' radio firmware"));
  }
}

void Ui::Refresh(double now) {
  (void)now;
  std::vector<DongleView> views;
  const fs::path dongleDir = PackageFolder("dongle");
  const uint16_t packaged = dongleDir.empty() ? 0 : lh::dongle_firmware::PackageVersion(dongleDir);
  // The driver's view of each slot, by receiver ("OHDG-.../3"), and device names.
  std::map<std::string, viewer::Receiver> rx;
  std::map<std::string, std::string> names;
  if (DriverRunning()) {
    for (const auto& r : telemetry_.Current().receivers)
      if (r.slot >= 0) rx[r.serial] = r;
    for (const auto& d : telemetry_.Current().devices)
      names[d.serial] = !d.name.empty() ? d.name : !d.model.empty() ? d.model : d.serial;
  }
  for (const auto& dongle : manager_.Dongles()) {
    DongleView v;
    v.dongle = dongle;
    v.state = dongle->Snapshot();
    const auto& st = v.state;
    if (!st.open) continue;
    const auto* board = lh::doorman_boards::Find(st.board, st.softdeviceVariant);
    v.label = (board ? std::string(board->indexRadio ? TR("Valve Index Radio") : board->display) : std::string(TR("Doorman Dongle"))) + "  " +
              dongle::ShortSerial(st.serial);
    v.canUpdateHere = st.Banked() && board && !dongleDir.empty() && lh::dongle_firmware::Has(dongleDir, *board);
    v.firmwareOld = packaged && st.firmware && st.firmware < packaged;
    std::array<LocalRadioJob, dongle::kSlots> local;
    {
      std::lock_guard lock(*jobMutex_);
      local = radioJobs_[st.serial];
    }
    for (int i = 0; i < st.slotCount; ++i) {
      const auto& s = st.slots[size_t(i)];
      if (!s.used) continue;
      DeviceRow d;
      d.slot = i;
      d.on = s.active;
      d.radio = s.active && s.radio ? s.radio : s.storedRadio;
      d.name = !s.nickname.empty() ? s.nickname : !s.id.model.empty() ? s.id.model : !s.id.serial.empty() ? s.id.serial : "";
      const auto r = rx.find(st.serial + "/" + std::to_string(i));
      if (r != rx.end()) {
        if (r->second.radio) d.radio = r->second.radio;
        d.on = r->second.linked;
        d.serial = r->second.connected;
        if (!r->second.connected.empty() && names.count(r->second.connected)) d.name = names[r->second.connected];
        if (r->second.update != "none") { d.update = r->second.update; d.progress = r->second.updateProgress; d.error = r->second.updateError; }
      }
      // the name: the one known now is remembered (by the radio's pair id), for when it's off
      if (!s.pairId.empty()) {
        if (!d.name.empty()) RememberName(s.pairId, d.name);
        else if (auto n = names_.find(s.pairId); n != names_.end()) d.name = n->second;
      }
      if (d.name.empty()) d.name = TR("Paired device");
      const auto& j = local[size_t(i)];
      if (!j.state.empty() && (r == rx.end() || d.update.empty())) { d.update = j.state; d.progress = j.progress; d.error = j.error; }
      d.incompatible = lh::radio::Incompatible(d.radio);
      d.outdated = lh::radio::Outdated(d.radio);
      v.devices.push_back(d);
    }
    views.push_back(std::move(v));
  }
  views_ = std::move(views);
  if (views_.size() == 1 && selected_.empty()) { selected_ = views_[0].state.serial; autoSelected_ = true; }
  // More than one dongle with something to update (its own firmware or a device's radio): the main page, so
  // all of them show. Not over a page picked by hand.
  int needing = 0;
  for (const auto& v : views_) {
    bool any = v.firmwareOld;
    for (const auto& d : v.devices) any |= d.outdated || d.incompatible;
    needing += any;
  }
  if (needing > 1 && autoSelected_ && !selected_.empty()) { selected_.clear(); autoSelected_ = false; }
  if (!selected_.empty() && std::none_of(views_.begin(), views_.end(), [&](const auto& v) { return v.state.serial == selected_; }) &&
      views_.size() > 1)
    selected_.clear();
}

// Device names by pair id, kept between runs ("pairId<TAB>name" lines).
static fs::path NamesFile() { return fs::u8path(lh::platform::DataDirectory() + "/updater-names.txt"); }
void Ui::LoadNames() {
  std::ifstream in(NamesFile());
  std::string line;
  while (std::getline(in, line))
    if (const size_t t = line.find('\t'); t != std::string::npos && t + 1 < line.size()) names_[line.substr(0, t)] = line.substr(t + 1);
}
void Ui::RememberName(const std::string& pairId, const std::string& name) {
  if (name.find_first_of("\t\n") != std::string::npos) return;
  std::string& n = names_[pairId];
  if (n == name) return;
  n = name;
  std::ofstream out(NamesFile(), std::ios::trunc);
  for (const auto& [id, nm] : names_) out << id << '\t' << nm << '\n';
}

// ---- updates ----

void Ui::StartRadio(DongleView& v, int slot) {
  const std::string serial = v.state.serial;
  if (DriverRunning()) {
    // The driver has the dongle: it runs the update and reports it in its telemetry.
    telemetry_.SendCommand("{\"cmd\":\"updateRadio\",\"receiver\":\"" + serial + "/" + std::to_string(slot) + "\"}");
    return;
  }
  const auto& s = v.state.slots[size_t(slot)];
  const uint32_t radio = s.active && s.radio ? s.radio : s.storedRadio;
  auto set = [mutex = jobMutex_, this, serial, slot](const std::string& state, float progress, const std::string& error) {
    std::lock_guard lock(*mutex);
    auto& j = radioJobs_[serial][size_t(slot)];
    j.state = state;
    j.progress = progress;
    j.error = error;
  };
  if (!s.active) { set("waiting", 0, ""); return; }   // started once it's on (AdvanceRuns)
  const fs::path dir = PackageFolder("radio");
  lh::radio::Image image;
  std::string error;
  const auto family = lh::radio::FamilyOf(radio);
  if (dir.empty() || !lh::radio::Parse(ReadAll(dir / lh::radio::FileName(family)), &image, &error) || image.family != family) {
    set("failed", 0, std::string(lh::radio::FileName(family)) + " is missing next to the app");
    return;
  }
  set("sending", 0, "");
  {
    std::lock_guard lock(*jobMutex_);
    radioJobs_[serial][size_t(slot)].target = image.version;
  }
  v.dongle->UpdateRadio(
      slot, image.data, image.version, [set](float p) { set("sending", p, ""); },
      [mutex = jobMutex_, this, serial, slot](bool ok, const std::string& message) {
        std::lock_guard lock(*mutex);
        auto& j = radioJobs_[serial][size_t(slot)];
        j.state = ok ? "turnOn" : "failed";
        j.error = ok ? std::string() : message;
        j.sentT = now_;
        j.left = false;   // gone only once it's seen gone: until then its version is the old one
      });
}

// The driver lets go of the dongle first (it would keep sending its own commands between ours, and
// the dongle's erase stalls them): the firmware goes in once it has.
void Ui::StartDongleUpdate(DongleView& v) {
  const std::string serial = v.state.serial;
  if (DriverRunning()) {
    telemetry_.SendCommand("{\"cmd\":\"holdDongle\",\"receiver\":\"" + serial + "\",\"seconds\":120}");
    std::lock_guard lock(*jobMutex_);
    dongleJobs_[serial] = {"holding", 0, "", now_, true};
    return;
  }
  WriteDongle(v);
}

void Ui::ReleaseDongle(const std::string& serial) {
  if (telemetry_.Connected()) telemetry_.SendCommand("{\"cmd\":\"holdDongle\",\"receiver\":\"" + serial + "\",\"seconds\":0}");
}

void Ui::WriteDongle(DongleView& v) {
  const std::string serial = v.state.serial;
  bool held = false;
  {
    std::lock_guard lock(*jobMutex_);
    held = dongleJobs_[serial].held;
  }
  const auto* board = lh::doorman_boards::Find(v.state.board, v.state.softdeviceVariant);
  const fs::path dir = PackageFolder("dongle");
  std::vector<uint8_t> image;
  auto& job = dongleJobs_[serial];
  if (!board || dir.empty() || !lh::dongle_firmware::Read(dir, *board, lh::doorman_boards::BankEntry(v.state.bank), &image) || image.size() < 1024) {
    std::lock_guard lock(*jobMutex_);
    job = {"failed", 0, TR("The dongle's firmware is missing next to the app"), now_, held};
    return;
  }
  {
    std::lock_guard lock(*jobMutex_);
    job = {"writing", 0, "", now_, held};
  }
  v.dongle->BankUpdate(
      std::move(image),
      [mutex = jobMutex_, this, serial](float p) { std::lock_guard lock(*mutex); dongleJobs_[serial].progress = p; },
      [mutex = jobMutex_, this, serial](bool ok, const std::string& message) {
        std::lock_guard lock(*mutex);
        auto& j = dongleJobs_[serial];
        j.state = ok ? "restarting" : "failed";
        j.error = ok ? std::string() : message;
        j.startT = now_;
      });
}

void Ui::StartRun(DongleView& v, bool ask) {
  // Devices that are off would miss their update: asked first.
  int off = 0;
  for (const auto& d : v.devices) off += !d.on;
  if (ask && off) { confirmFor_ = v.state.serial; return; }
  Run& run = runs_[v.state.serial];
  run = {};
  run.active = true;
  for (const auto& d : v.devices) {
    // Off with an old (or unknown) radio: waits for it to be turned on.
    if (d.outdated || (!d.on && !d.radio)) {
      run.radios.insert(d.slot);
      StartRadio(v, d.slot);
    }
  }
  StartOldRepeaters(v);   // over the air, before the dongle's own (it waits for them)
  run.dongleNext = v.firmwareOld && v.canUpdateHere;
}

void Ui::AdvanceRuns(double now) {
  // Local radio jobs: waiting ones start once their device is on; restarted ones are done once it's
  // back on the new radio.
  for (auto& v : views_) {
    for (const auto& d : v.devices) {
      LocalRadioJob j;
      {
        std::lock_guard lock(*jobMutex_);
        j = radioJobs_[v.state.serial][size_t(d.slot)];
      }
      if (j.state == "waiting" && d.on && !DriverRunning()) StartRadio(v, d.slot);
      if (j.state == "turnOn") {
        std::lock_guard lock(*jobMutex_);
        auto& live = radioJobs_[v.state.serial][size_t(d.slot)];
        const auto& s = v.state.slots[size_t(d.slot)];
        if (!s.active) { live.left = true; live.backT = -1; }
        else if (s.radio && s.radio == live.target) live.state = "done";
        else if (s.radio && live.left) {   // back, still old: only a failure after a while (the first read can be stale)
          if (live.backT < 0) live.backT = now;
          if (now - live.backT > 20) { live.state = "failed"; live.error = TR("the update didn't install; try again"); }
        }
      }
    }
    // The driver has let go of it (it closes within a pass; a moment more for the OS): written now.
    bool write = false;
    {
      std::lock_guard lock(*jobMutex_);
      auto it = dongleJobs_.find(v.state.serial);
      if (it != dongleJobs_.end() && it->second.state == "holding" && now - it->second.startT > 1.5) write = true;
      // The dongle back after its restart.
      if (it != dongleJobs_.end() && it->second.state == "restarting" && !v.firmwareOld) it->second.state = "done";
    }
    if (write) WriteDongle(v);
  }
  std::vector<std::string> release;
  {
    std::lock_guard lock(*jobMutex_);
    for (auto& [serial, j] : dongleJobs_) {
      // gone and never back with the new firmware
      if (j.state == "restarting" && now - j.startT > 30) { j.state = "failed"; j.error = TR("it didn't come back: unplug it and plug it back in"); }
      // over: the driver takes it back
      if (j.held && (j.state == "done" || j.state == "failed")) { j.held = false; release.push_back(serial); }
    }
  }
  for (const auto& serial : release) ReleaseDongle(serial);
  // A run's dongle update follows its radios: once none is still being sent.
  for (auto& [serial, run] : runs_) {
    if (!run.active) continue;
    auto v = std::find_if(views_.begin(), views_.end(), [&](const auto& x) { return x.state.serial == serial; });
    if (v == views_.end()) continue;
    bool sending = false;
    for (const auto& d : v->devices)
      if (run.radios.count(d.slot) && (d.update == "sending" || d.update == "checking" || d.update == "restarting")) sending = true;
    {   // its repeaters: the main's restart would cut their update off
      std::lock_guard lock(*jobMutex_);
      for (int k = 0; k < dongle::kMaxRepeaters; ++k)
        if ((v->state.autoMask >> k) & 1) {
          const auto it = repJobs_.find(v->state.autoReps[size_t(k)].serial);
          if (it != repJobs_.end() && it->second.state == "sending") sending = true;
        }
    }
    if (!sending && run.dongleNext && !run.dongleStarted && now - startT_ > 1) {
      run.dongleStarted = true;
      StartDongleUpdate(*v);
    }
    if (!sending && (!run.dongleNext || run.dongleStarted)) run.active = false;
  }
}

// ---- drawing ----

void Ui::Draw(float width, float height) {
  lh::i18n::Poll();   // a language picked in another app
  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(ImVec2(width, height));
  ImGui::Begin("##updater", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
  lh::ui::Snow(ImGui::GetWindowDrawList(), ImGui::GetWindowPos(), ImGui::GetWindowSize());
  const float fs = ImGui::GetFontSize();
  if (logo_) {
    ImGui::Image(ImTextureRef(ImTextureID(logo_)), ImVec2(fs * 2.4f, fs * 2.4f));
    ImGui::SameLine();
  }
  ImGui::BeginGroup();
  ImGui::PushFont(g_title);
  ImGui::TextUnformatted(TR("Doorman Firmware Updater"));
  ImGui::PopFont();
  ImGui::TextColored(kMuted, "%s", DriverRunning() ? TR("openhouse is running") : TR("openhouse isn't running"));
  ImGui::EndGroup();
  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();
  const float w = ImGui::GetContentRegionAvail().x;
  DongleView* shown = nullptr;
  for (auto& v : views_)
    if (v.state.serial == selected_) shown = &v;
  if (views_.empty()) {
    ImGui::TextColored(kMuted, "%s", now_ - startT_ < 3 ? TR("Looking for dongles...") : TR("No Doorman Dongles plugged in"));
  } else if (!shown) {
    DrawPicker(w);
  } else {
    if (views_.size() > 1 && BigButton(TR("< Dongles"))) selected_.clear();
    DrawDongle(*shown, w);
  }
  // The question before updating with devices off.
  if (!confirmFor_.empty()) ImGui::OpenPopup(TR("Devices off"));
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(std::min(w, fs * 26), 0));
  if (ImGui::BeginPopupModal(TR("Devices off"), nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize)) {
    ImGui::PushTextWrapPos(0);
    ImGui::TextColored(kWarn, TR("Turn all your devices on first"));
    ImGui::TextUnformatted(TR("Are you sure you want to update?"));
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    const float bw = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2;
    if (TintButton(TR("Update"), kGood, bw)) {
      for (auto& v : views_)
        if (v.state.serial == confirmFor_) StartRun(v, false);
      confirmFor_.clear();
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (BigButton(TR("Cancel"), bw)) { confirmFor_.clear(); ImGui::CloseCurrentPopup(); }
    ImGui::EndPopup();
  }
  ImGui::End();
}

void Ui::DrawPicker(float width) {
  ImGui::TextUnformatted(TR("Select the dongle"));
  ImGui::Spacing();
  for (auto& v : views_) {
    int old = 0, off = 0;
    for (const auto& d : v.devices) old += d.outdated, off += !d.on;
    std::string sub = lh::i18n::Fmt(v.firmwareOld ? TR("Firmware %s, update available") : TR("Firmware %s, up to date"), Hex4(v.state.firmware).c_str());
    if (old) sub += ", " + lh::i18n::Fmt(TRN("%d device to update", "%d devices to update", old), old);
    ImGui::PushID(v.state.serial.c_str());
    const ImVec4 tint = v.firmwareOld || old ? kWarn : kGood;
    if (TintButton(("##pick" + v.state.serial).c_str(), tint, width)) { selected_ = v.state.serial; autoSelected_ = false; }
    const ImVec2 a = ImGui::GetItemRectMin();
    ImGui::GetWindowDrawList()->AddText(ImVec2(a.x + ImGui::GetFontSize() * 0.8f, a.y + ImGui::GetFontSize() * 0.25f), IM_COL32_WHITE,
                                        v.label.c_str());
    ImGui::GetWindowDrawList()->AddText(ImVec2(a.x + ImGui::GetFontSize() * 0.8f, a.y + ImGui::GetFontSize() * 1.35f),
                                        ImGui::GetColorU32(tint), sub.c_str());
    ImGui::PopID();
  }
}

void Ui::DrawDongle(DongleView& v, float width) {
  const float fs = ImGui::GetFontSize();
  const auto& st = v.state;
  ImGui::PushFont(g_title);
  ImGui::TextUnformatted(v.label.c_str());
  ImGui::PopFont();
  // The dongle's firmware.
  DongleJob job;
  {
    std::lock_guard lock(*jobMutex_);
    if (auto it = dongleJobs_.find(st.serial); it != dongleJobs_.end()) job = it->second;
  }
  const fs::path dongleDir = PackageFolder("dongle");
  const uint16_t packaged = dongleDir.empty() ? 0 : lh::dongle_firmware::PackageVersion(dongleDir);
  if (job.state == "holding") {
    ImGui::TextColored(kInfo, TR("Dongle firmware: getting the dongle from openhouse..."));
  } else if (job.state == "writing") {
    ImGui::TextColored(kInfo, TR("Dongle firmware: updating"));
    ImGui::ProgressBar(job.progress, ImVec2(-1, 0));
  } else if (job.state == "restarting") {
    ImGui::TextColored(kInfo, TR("Dongle firmware: restarting..."));
  } else if (job.state == "failed") {
    ImGui::TextColored(kBad, TR("Dongle update failed: %s"), job.error.c_str());
  } else if (!packaged) {
    ImGui::TextColored(kMuted, TR("Dongle firmware %s (no firmware files next to the app)"), Hex4(st.firmware).c_str());
  } else if (v.firmwareOld) {
    ImGui::TextColored(kWarn, TR("Dongle firmware %s, update to %s"), Hex4(st.firmware).c_str(), Hex4(packaged).c_str());
    if (!v.canUpdateHere)
      ImGui::TextColored(kMuted, "%s", st.IndexRadio() ? TR("Update it from openhouse-installer") : TR("Too old to update here: use openhouse-installer"));
  } else {
    ImGui::TextColored(kGood, TR("Dongle firmware %s, up to date"), Hex4(st.firmware).c_str());
  }
  if ((options_.automatic && !autoStarted_) || !options_.device.empty())
    ImGui::TextColored(kInfo, TR("Starting the update..."));
  ImGui::Spacing();
  ImGui::SeparatorText(TR("Devices"));
  // The list scrolls; the Update button stays at the bottom.
  const float footer = fs * 7.4f;
  ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
  ImGui::BeginChild("list", ImVec2(width, std::max(fs * 4, ImGui::GetContentRegionAvail().y - footer)));
  ImGui::PopStyleColor();
  const float inner = ImGui::GetContentRegionAvail().x;
  if (v.devices.empty()) ImGui::TextColored(kMuted, TR("Nothing paired"));
  for (const auto& d : v.devices) DrawDevice(v, d, inner);
  DrawRepeaters(v, inner);
  ImGui::EndChild();
  ImGui::Separator();
  ImGui::Spacing();
  // Update: every old radio, then the dongle.
  int old = 0, off = 0, offUnknown = 0;
  bool running = runs_[st.serial].active;
  for (const auto& d : v.devices) {
    old += d.outdated && d.update != "done";
    off += !d.on;
    offUnknown += !d.on && !d.radio;
    running |= d.update == "sending" || d.update == "checking" || d.update == "restarting";
  }
  const bool dongleOld = v.firmwareOld && v.canUpdateHere && job.state != "done";
  const bool something = dongleOld || old || offUnknown;
  if (!something && !running) {
    ImGui::TextColored(kGood, "%s", off ? TR("Everything that's on is up to date") : TR("Everything is up to date"));
    if (off) ImGui::TextColored(kMuted, TR("Turn on the devices that are off to check them too"));
    return;
  }
  if (off) ImGui::TextColored(kWarn, TRN("%d paired device is off", "%d paired devices are off", off), off);
  ImGui::BeginDisabled(running || job.state == "holding" || job.state == "writing" || job.state == "restarting");
  if (TintButton(running ? TR("Updating...") : TR("Update"), kGood, width)) StartRun(v, true);
  ImGui::EndDisabled();
  ImGui::TextColored(kMuted, "%s", dongleOld && old ? TR("The devices first, then the dongle") : dongleOld ? TR("The dongle restarts: devices drop for a few seconds")
                                                                                                    : TR("Each device restarts when it's done"));
}

void Ui::DrawDevice(const DongleView& v, const DeviceRow& d, float width) {
  (void)v;
  const float fs = ImGui::GetFontSize();
  (void)fs;
  ImGui::PushID(d.slot);
  CardBegin(width);
  ImVec4 c = !d.on ? kMuted : d.incompatible ? kBad : d.outdated ? kWarn : kGood;
  std::string state;
  if (d.update == "waiting") c = kWarn, state = TR("Waiting for the device to be turned on, please turn it on!");
  else if (d.update == "sending") c = kInfo, state = TR("Updating");
  else if (d.update == "checking") c = kInfo, state = TR("Checking the firmware");
  else if (d.update == "restarting") c = kInfo, state = TR("Restarting");
  else if (d.update == "turnOn") c = kWarn, state = TR("Turn on the device to verify the update");
  else if (d.update == "done" && !d.outdated) c = kGood, state = TR("Updated");
  else if (d.update == "failed") c = kBad, state = lh::i18n::Fmt(TR("Update failed: %s"), d.error.c_str());
  else if (!d.on && !d.radio) state = TR("Off, turn it on to check");
  else if (!d.on && d.outdated) c = kWarn, state = TR("Off, turn it on to update");
  else if (!d.on) state = TR("Off, up to date");
  else if (d.incompatible) state = TR("Update is required to use it with this version of openhouse. Update it");
  else if (d.outdated) state = TR("Update available");
  else state = TR("Up to date");
  CardLine(c, d.name, lh::i18n::Fmt(TR("slot %d"), d.slot + 1) + (d.radio ? "  " + Hex8(d.radio) : ""), state);
  if (d.update == "sending") ImGui::ProgressBar(d.progress, ImVec2(-1, fs * 0.6f), "");
  CardEnd();
  ImGui::PopID();
}

// A device or repeater row: a bordered card, thinner than the default padding so ten fit.
void Ui::CardBegin(float width) {
  const float fs = ImGui::GetFontSize();
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(fs * 0.5f, fs * 0.12f));
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(fs * 0.4f, fs * 0.15f));
  ImGui::BeginChild("card", ImVec2(width, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding);
}
// One line: a dot, the name and a muted note on the left, the state on the right; the state on a line of its own
// (wrapped) when it doesn't fit there.
void Ui::CardLine(const ImVec4& c, const std::string& name, const std::string& note, const std::string& state) {
  Dot(c);
  ImGui::TextUnformatted(name.c_str());
  if (!note.empty()) { ImGui::SameLine(); ImGui::TextColored(kMuted, "%s", note.c_str()); }
  if (state.empty()) return;
  const float right = ImGui::GetWindowContentRegionMax().x, w = ImGui::CalcTextSize(state.c_str()).x;
  ImGui::SameLine();
  const float x = ImGui::GetCursorPosX() + ImGui::GetFontSize() * 0.6f;
  if (x + w <= right) {
    ImGui::SameLine(right - w);
    ImGui::TextColored(c, "%s", state.c_str());
  } else {
    ImGui::NewLine();
    ImGui::PushTextWrapPos(0);
    ImGui::TextColored(c, "%s", state.c_str());
    ImGui::PopTextWrapPos();
  }
}
void Ui::CardEnd() {
  ImGui::EndChild();
  ImGui::PopStyleVar(2);
  ImGui::Dummy(ImVec2(0, ImGui::GetFontSize() * 0.02f));
}

// --device: SteamVR's Update on that device or repeater. Its dongle older than the package: the whole run (its
// devices and repeaters, then the dongle, which they need to match). Otherwise just that one, right away.
// Waits (a few seconds at most) for the dongle that has it to show up.
void Ui::StartAsked(double now) {
  if (deviceT_ < 0) deviceT_ = now;
  const std::string want = options_.device;
  for (auto& v : views_) {
    int slot = -1, rep = -1;
    for (const auto& d : v.devices) if (!d.serial.empty() && d.serial == want) slot = d.slot;
    // a repeater: OHDG- and the first 8 digits of its serial, as SteamVR shows it
    auto id8 = [](std::string s) {
      if (s.rfind("OHDG-", 0) == 0) s = s.substr(5);
      for (auto& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
      return s.substr(0, 8);
    };
    for (int k = 0; k < dongle::kMaxRepeaters; ++k)
      if ((v.state.autoMask >> k) & 1 && !v.state.autoReps[size_t(k)].serial.empty() &&
          want.rfind("OHDG-", 0) == 0 && id8(v.state.autoReps[size_t(k)].serial) == id8(want)) rep = k;
    if (slot < 0 && rep < 0 && want != v.state.serial) continue;
    options_.device.clear();
    selected_ = v.state.serial; autoSelected_ = false;
    if (v.firmwareOld && v.canUpdateHere) { if (!runs_[v.state.serial].active) StartRun(v, false); return; }
    if (slot >= 0) {
      Run& run = runs_[v.state.serial];
      if (!run.active) { run = {}; run.active = true; }
      run.radios.insert(slot);
      StartRadio(v, slot);
    } else if (rep >= 0) {
      const std::string serial = v.state.autoReps[size_t(rep)].serial;
      { std::lock_guard lock(*jobMutex_); repJobs_[serial] = RepJob{"sending", "", 0}; }
      StartRepeater(v, rep, serial);
    }
    return;
  }
  if (now - deviceT_ > 15) options_.device.clear();   // not found: just the window
}

// A repeater of dongle v (id k) updated over the air, through v (firmware 0x0035+ on both).
void Ui::StartRepeater(const DongleView& v, int k, const std::string& serial) {
  const fs::path dongleDir = PackageFolder("dongle");
  auto mu = jobMutex_;
  v.dongle->RepeaterBankUpdate(
      k,
      [dongleDir](int board, bool sd, int bank) {
        std::vector<uint8_t> img;
        const auto* b = lh::doorman_boards::Find(board, sd);
        if (b) lh::dongle_firmware::Read(dongleDir, *b, lh::doorman_boards::BankEntry(bank), &img);
        return img;
      },
      [this, mu, serial](float f) { std::lock_guard l(*mu); repJobs_[serial].progress = f; },
      [this, mu, serial](bool ok, const std::string& msg) {
        std::lock_guard l(*mu);
        repJobs_[serial] = RepJob{ok ? "done" : "failed", ok ? "" : msg, 1};
      });
}

// The repeaters of v that can be updated over the air now: older than the package, not plugged in here (USB is
// the way then), 0x0035+ on both ends, not started yet. Started; how many.
int Ui::StartOldRepeaters(const DongleView& v) {
  const fs::path dongleDir = PackageFolder("dongle");
  const uint16_t packaged = dongleDir.empty() ? 0 : lh::dongle_firmware::PackageVersion(dongleDir);
  const auto& st = v.state;
  int n = 0;
  for (int k = 0; k < dongle::kMaxRepeaters; ++k) {
    if (!((st.autoMask >> k) & 1)) continue;
    const auto& r = st.autoReps[size_t(k)];
    if (r.serial.empty() || !packaged || !r.firmware || r.firmware >= packaged) continue;
    if (st.firmware < 0x0035 || r.firmware < 0x0035) continue;
    bool onUsb = false;
    for (const auto& o : views_) onUsb |= o.state.serial.find(r.serial) != std::string::npos;
    if (onUsb) continue;
    {
      std::lock_guard lock(*jobMutex_);
      RepJob& j = repJobs_[r.serial];
      if (!j.state.empty()) continue;   // running, done, or failed once: by hand from here
      j = RepJob{"sending", "", 0};
    }
    StartRepeater(v, k, r.serial);
    n++;
  }
  return n;
}

void Ui::DrawRepeaters(const DongleView& v, float width) {
  (void)width;
  const auto& st = v.state;
  std::vector<const dongle::DongleState::AutoRep*> reps;
  for (int k = 0; k < dongle::kMaxRepeaters; ++k)
    if ((st.autoMask >> k) & 1) reps.push_back(&st.autoReps[size_t(k)]);
  if (reps.empty()) return;
  const fs::path dongleDir = PackageFolder("dongle");
  const uint16_t packaged = dongleDir.empty() ? 0 : lh::dongle_firmware::PackageVersion(dongleDir);
  ImGui::SeparatorText(TR("Repeaters"));
  for (int k = 0; k < dongle::kMaxRepeaters; ++k) {
    if (!((st.autoMask >> k) & 1)) continue;
    const auto* r = &st.autoReps[size_t(k)];
    const bool old = packaged && r->firmware && r->firmware < packaged;
    // plugged in here by cable too: updated over USB, on its own page
    bool onUsb = false;
    for (const auto& o : views_) onUsb |= !r->serial.empty() && o.state.serial == r->serial;
    // wireless needs 0x0035+ on both ends
    const bool air = st.firmware >= 0x0035 && r->firmware >= 0x0035;
    RepJob j;
    {
      std::lock_guard lock(*jobMutex_);
      j = repJobs_[r->serial];
    }
    ImVec4 c = old ? kWarn : kGood;
    std::string state;
    if (j.state == "sending") c = kInfo, state = j.progress > 0 ? TR("Updating") : TR("Starting the update...");
    else if (j.state == "done") c = kGood, state = TR("Updated, restarting");
    else if (j.state == "failed") c = kBad, state = lh::i18n::Fmt(TR("Update failed: %s"), j.error.c_str());
    else if (!old) state = TR("Up to date");
    else if (onUsb) state = TR("Update available: update it on its own page");
    else if (!air) state = TR("Update available: plug it in here to update it");
    else state = TR("Update available");
    ImGui::PushID("repeater");   // (apart from the device cards, which use the slot number)
    ImGui::PushID(k);
    CardBegin(width);
    const bool button = old && air && !onUsb && j.state != "sending" && j.state != "done";
    CardLine(c, lh::i18n::Fmt(TR("Repeater %s"), dongle::ShortSerial(r->serial).c_str()), r->firmware ? Hex4(r->firmware) : "", button ? "" : state);
    if (button) {
      ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - ImGui::CalcTextSize(TR("Update")).x - ImGui::GetStyle().FramePadding.x * 2);
      if (ImGui::SmallButton(j.state == NOTR("failed") ? TR("Retry") : TR("Update"))) {
        { std::lock_guard lock(*jobMutex_); repJobs_[r->serial] = RepJob{"sending", "", 0}; }
        StartRepeater(v, k, r->serial);
      }
    }
    if (button && j.state == "failed") {
      ImGui::PushTextWrapPos(0);
      ImGui::TextColored(kBad, "%s", state.c_str());
      ImGui::PopTextWrapPos();
    }
    if (j.state == "sending") ImGui::ProgressBar(j.progress, ImVec2(-1, ImGui::GetFontSize() * 0.6f), "");
    CardEnd();
    ImGui::PopID();
    ImGui::PopID();
  }
}

}  // namespace openhouse::updater
