// Raw HID capture format (.lhraw).
//
// Stores HID reports byte-for-byte with host read time, so captures can be
// re-decoded by improved parsers and replayed into the tracker exactly as a live
// device would feed it.
//
// Written gzip-compressed as it's recorded (zlib level 1: the zip a bug report puts it in then stores it
// as it is, instead of compressing 100+ MB after recording stopped). Read either way: plain files from
// before still open. Several such files joined end to end (gzip members, each "LHRAW001" and its
// endpoints) read as one: the recent capture's segments (SetRecent) are saved that way.
//
// File: "LHRAW001" then records:
//   u8 type
//   type 1 (Endpoint):  u16 ep, u16 vid, u16 pid, u8 iface, u8 kind, str serial,
//                       i8 gyroRange, i8 accelRange, str configJson
//   type 2 (Report):    f64 hostTime, u16 ep, u8 lastInBatch, u16 len, bytes
// str = u32 len + bytes. Little endian.
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <functional>
#include <string>
#include <vector>

namespace lh::usb {

// Buttons: a wired device's input interface (iface 2; libsurvive's TRACKER*_BUTTONS).
enum class EndpointKind : uint8_t { Imu = 0, Optical = 1, Wireless = 2, Buttons = 3 };

struct EndpointInfo {
  uint16_t ep = 0;
  uint16_t vid = 0, pid = 0;
  uint8_t iface = 0;
  EndpointKind kind = EndpointKind::Imu;
  std::string serial;
  int8_t gyroRange = -1, accelRange = -1;
  std::string configJson;
};

struct RawReport {
  double hostTime = 0;
  uint16_t ep = 0;
  bool lastInBatch = false;
  std::vector<uint8_t> data;
};

class RawCaptureWriter {
 public:
  RawCaptureWriter() = default;
  RawCaptureWriter(const RawCaptureWriter&) = delete;
  RawCaptureWriter& operator=(const RawCaptureWriter&) = delete;
  ~RawCaptureWriter();
  bool Open(const std::string& path);
  void Close();
  void WriteEndpoint(const EndpointInfo& e);
  void WriteReport(double hostTime, uint16_t ep, bool last, const uint8_t* data, size_t len);
  bool IsOpen() const;
  // Includes buffered write/close failures; safe to poll from another thread.
  bool Healthy() const { return !failed_.load(); }

  // The recent capture: besides any Open() file, always the last `keep` segments of `seconds` each, in
  // `dir` (recent-N.lhraw), each starting with every endpoint seen so far. Empty dir: off.
  void SetRecent(const std::string& dir, double seconds = 60, int keep = 6);
  // The recent capture so far (oldest segment first), as one file; false when there's none.
  bool SaveRecent(const std::string& path, std::string* error = nullptr);

 private:
  struct File {  // one gzip output
    void* gz = nullptr;  // gzFile
    std::string path;
    ~File();
  };
  void Put(File& f, const void* data, size_t n);
  void PutEndpoint(File& f, const EndpointInfo& e);
  void Rotate(double hostTime);
  mutable std::mutex mutex_;  // the USB thread and Doorman dongles write; the driver saves
  std::unique_ptr<File> main_, recent_;
  std::map<uint16_t, EndpointInfo> endpoints_;  // every one seen: each recent segment starts with them
  std::string recentDir_;
  double recentSeconds_ = 60, recentStart_ = -1;
  int recentKeep_ = 6, recentIndex_ = 0;
  std::deque<std::string> recentFiles_;
  std::atomic<bool> failed_{false};
};

class RawCaptureReader {
 public:
  RawCaptureReader() = default;
  RawCaptureReader(const RawCaptureReader&) = delete;
  RawCaptureReader& operator=(const RawCaptureReader&) = delete;
  ~RawCaptureReader();
  bool Open(const std::string& path);
  // Calls onEndpoint / onReport in file order. Returns false on format error.
  bool ReadAll(const std::function<void(const EndpointInfo&)>& onEndpoint,
               const std::function<void(const RawReport&)>& onReport);

 private:
  void* gz_ = nullptr;  // gzFile
};

}  // namespace lh::usb
