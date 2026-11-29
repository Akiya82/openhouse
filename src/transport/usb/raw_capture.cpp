#include "raw_capture.hpp"

#include <zlib.h>

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>

namespace lh::usb {
namespace {
constexpr char kMagic[8] = {'L', 'H', 'R', 'A', 'W', '0', '0', '1'};

gzFile OpenGz(const std::string& path, const char* mode) {
#ifdef _WIN32
  return gzopen_w(std::filesystem::u8path(path).wstring().c_str(), mode);
#else
  return gzopen(path.c_str(), mode);
#endif
}

template <typename T>
void Append(std::string& out, T v) { out.append(reinterpret_cast<const char*>(&v), sizeof v); }
void AppendString(std::string& out, const std::string& s) {
  Append<uint32_t>(out, uint32_t(s.size()));
  out += s;
}

template <typename T>
bool R(gzFile f, T& v) { return gzread(f, &v, sizeof v) == int(sizeof v); }
bool RS(gzFile f, std::string& s) {
  uint32_t n;
  if (!R(f, n) || n > (64u << 20)) return false;
  s.resize(n);
  return n == 0 || gzread(f, s.data(), n) == int(n);
}

std::string EndpointRecord(const EndpointInfo& e) {
  std::string r;
  Append<uint8_t>(r, 1);
  Append(r, e.ep); Append(r, e.vid); Append(r, e.pid); Append(r, e.iface); Append(r, uint8_t(e.kind));
  AppendString(r, e.serial);
  Append(r, e.gyroRange); Append(r, e.accelRange);
  AppendString(r, e.configJson);
  return r;
}
}  // namespace

RawCaptureWriter::File::~File() {
  if (gz) gzclose(gzFile(gz));
}

RawCaptureWriter::~RawCaptureWriter() {
  Close();
  SetRecent("");
}

bool RawCaptureWriter::IsOpen() const {
  std::lock_guard lock(mutex_);
  return main_ != nullptr;
}

void RawCaptureWriter::Put(File& f, const void* data, size_t n) {
  if (!f.gz) return;
  if (gzwrite(gzFile(f.gz), data, unsigned(n)) != int(n)) failed_ = true;
}

void RawCaptureWriter::PutEndpoint(File& f, const EndpointInfo& e) {
  const std::string r = EndpointRecord(e);
  Put(f, r.data(), r.size());
}

bool RawCaptureWriter::Open(const std::string& path) {
  Close();
  std::lock_guard lock(mutex_);
  failed_ = false;
  auto f = std::make_unique<File>();
  f->path = path;
  f->gz = OpenGz(path, "wb1");  // fast: a few % of one core at the highest rate devices send
  if (!f->gz) { failed_ = true; return false; }
  Put(*f, kMagic, 8);
  if (failed_) return false;
  main_ = std::move(f);
  return true;
}

void RawCaptureWriter::Close() {
  std::lock_guard lock(mutex_);
  if (main_ && main_->gz && gzclose(gzFile(main_->gz)) != Z_OK) failed_ = true;
  if (main_) main_->gz = nullptr;
  main_.reset();
}

void RawCaptureWriter::WriteEndpoint(const EndpointInfo& e) {
  std::lock_guard lock(mutex_);
  endpoints_[e.ep] = e;
  if (main_) PutEndpoint(*main_, e);
  if (recent_) PutEndpoint(*recent_, e);
}

void RawCaptureWriter::WriteReport(double hostTime, uint16_t ep, bool last, const uint8_t* data, size_t len) {
  std::lock_guard lock(mutex_);
  if (!main_ && recentDir_.empty()) return;
  if (len > std::numeric_limits<uint16_t>::max()) { failed_ = true; return; }
  if (!recentDir_.empty() && (!recent_ || hostTime - recentStart_ >= recentSeconds_ || hostTime < recentStart_)) Rotate(hostTime);
  std::string r;
  r.reserve(len + 16);
  Append<uint8_t>(r, 2);
  Append(r, hostTime); Append(r, ep); Append<uint8_t>(r, last ? 1 : 0); Append<uint16_t>(r, uint16_t(len));
  r.append(reinterpret_cast<const char*>(data), len);
  if (main_) Put(*main_, r.data(), r.size());
  if (recent_) Put(*recent_, r.data(), r.size());
}

// The next recent segment, dropping the oldest past recentKeep_ (under mutex_).
void RawCaptureWriter::Rotate(double hostTime) {
  recent_.reset();
  std::error_code ec;
  while (int(recentFiles_.size()) >= recentKeep_) {
    std::filesystem::remove(std::filesystem::u8path(recentFiles_.front()), ec);
    recentFiles_.pop_front();
  }
  auto f = std::make_unique<File>();
  f->path = recentDir_ + "/recent-" + std::to_string(recentIndex_++ % (recentKeep_ + 1)) + ".lhraw";
  f->gz = OpenGz(f->path, "wb1");
  recentStart_ = hostTime;
  if (!f->gz) return;  // tried again at the next segment
  Put(*f, kMagic, 8);
  for (const auto& [ep, e] : endpoints_) PutEndpoint(*f, e);
  recentFiles_.push_back(f->path);
  recent_ = std::move(f);
}

void RawCaptureWriter::SetRecent(const std::string& dir, double seconds, int keep) {
  std::lock_guard lock(mutex_);
  recent_.reset();
  std::error_code ec;
  for (const auto& p : recentFiles_) std::filesystem::remove(std::filesystem::u8path(p), ec);
  recentFiles_.clear();
  recentDir_ = dir;
  recentSeconds_ = seconds;
  recentKeep_ = std::max(keep, 2);
  recentStart_ = -1;
  if (dir.empty()) return;
  std::filesystem::create_directories(std::filesystem::u8path(dir), ec);
  // Leftovers from an earlier run: an older session, not this one.
  for (const auto& e : std::filesystem::directory_iterator(std::filesystem::u8path(dir), ec))
    if (e.path().filename().string().rfind("recent-", 0) == 0) std::filesystem::remove(e.path(), ec);
}

bool RawCaptureWriter::SaveRecent(const std::string& path, std::string* error) {
  std::lock_guard lock(mutex_);
  if (recentFiles_.empty()) {
    if (error) *error = "nothing recorded yet";
    return false;
  }
  // Close the segment being written (its gzip member complete), join them all, start the next one.
  const double start = recentStart_;
  recent_.reset();
  std::ofstream out(std::filesystem::u8path(path), std::ios::binary);
  for (const auto& p : recentFiles_) {
    std::ifstream in(std::filesystem::u8path(p), std::ios::binary);
    out << in.rdbuf();
  }
  out.close();
  // A fresh segment from here (the endpoints again), keeping the ones saved for the next save.
  recentStart_ = start;
  Rotate(start);
  if (!out) {
    if (error) *error = "couldn't write " + path;
    return false;
  }
  return true;
}

RawCaptureReader::~RawCaptureReader() {
  if (gz_) gzclose(gzFile(gz_));
}

bool RawCaptureReader::Open(const std::string& path) {
  if (gz_) gzclose(gzFile(gz_));
  gzFile f = OpenGz(path, "rb");  // plain files too (gzread passes them through)
  gz_ = f;
  if (!f) return false;
  gzbuffer(f, 1 << 18);
  char m[8];
  if (gzread(f, m, 8) == 8 && std::memcmp(m, kMagic, 8) == 0) return true;
  gzclose(f);
  gz_ = nullptr;
  return false;
}

bool RawCaptureReader::ReadAll(const std::function<void(const EndpointInfo&)>& onEndpoint,
                               const std::function<void(const RawReport&)>& onReport) {
  if (!gz_) return false;
  gzFile f = gzFile(gz_);
  std::map<uint16_t, std::string> seen;  // ep -> its record: a joined file repeats them at every segment
  uint8_t type;
  while (R(f, type)) {
    if (type == uint8_t(kMagic[0])) {  // the next joined file's header
      char m[7];
      if (gzread(f, m, 7) != 7 || std::memcmp(m, kMagic + 1, 7) != 0) return false;
    } else if (type == 1) {
      EndpointInfo e;
      uint8_t kind;
      if (!(R(f, e.ep) && R(f, e.vid) && R(f, e.pid) && R(f, e.iface) && R(f, kind) && RS(f, e.serial) &&
            R(f, e.gyroRange) && R(f, e.accelRange) && RS(f, e.configJson)))
        return false;
      if (kind > uint8_t(EndpointKind::Buttons) || e.gyroRange < -1 || e.gyroRange > 3 ||
          e.accelRange < -1 || e.accelRange > 3) return false;
      e.kind = EndpointKind(kind);
      std::string record = EndpointRecord(e);
      auto& before = seen[e.ep];
      if (before == record) continue;  // the same endpoint again
      before = std::move(record);
      onEndpoint(e);
    } else if (type == 2) {
      RawReport r;
      uint8_t last;
      uint16_t len;
      if (!(R(f, r.hostTime) && R(f, r.ep) && R(f, last) && R(f, len))) return false;
      if (!std::isfinite(r.hostTime) || last > 1) return false;
      r.lastInBatch = last != 0;
      r.data.resize(len);
      if (len && gzread(f, r.data.data(), len) != int(len)) return false;
      onReport(r);
    } else {
      return false;
    }
  }
  int err = Z_OK;
  gzerror(f, &err);
  return err == Z_OK || err == Z_BUF_ERROR;  // a recording cut short (vrserver killed) ends mid-record
}

}  // namespace lh::usb
