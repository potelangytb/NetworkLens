// =============================================================================
//  NetworkLens v0.1.0 - SINGLE-HEADER library (stb style: single file)
//  License: MIT - Copyright (c) 2026 Pierre Lang
//
//  Usage in your project:
//    - Anywhere: #include "networklens.hpp"
//    - In ONE .cpp file, before the include: #define NETWORKLENS_IMPLEMENTATION
//    - Visualization (viewer EMBEDDED in this file, nothing else to distribute):
//          nl::WriteViewerHtmlFile("networklens_viewer.html");   // once
//          session->ExportBinaryFile("session.nls");              // on each capture
//      then drag the .nls into the viewer page (browser, no installation).
//    - Complete disable: -DNETWORKLENS_ENABLE=0
//
//  Compile demo directly (no other file needed):
//    g++ -std=c++17 -DNETWORKLENS_IMPLEMENTATION -DNETWORKLENS_DEMO
//        -x c++ networklens.hpp -o demo -pthread && ./demo
// =============================================================================
#ifndef NETWORKLENS_HPP
#define NETWORKLENS_HPP

// ----------------------------------------------------------------------------
//  1. Declarations (core)
// ----------------------------------------------------------------------------
// =============================================================================
//  NetworkLens v0.1.0 - application network diagnostics for multiplayer games
//  C++17 core, dependency-free, socket-free, zero runtime allocation during gameplay.
//
//  Minimal integration:
//
//      #include "networklens.hpp"
//      NL_Init();                              // 1. on startup
//      NL_RecordSent("Vehicle_01", nbBytes); // 2. on each (de)serialization
//      NL_FrameMark();                         // 3. once per frame
//      NL_Shutdown();                          // 4. on shutdown
//
//  Complete compilation disable: -DNETWORKLENS_ENABLE=0
//  (NL_* macros = no-op; direct calls to nl:: remain valid: empty stubs).
//
//  Option: -DNETWORKLENS_NO_FILE_IO removes functions using <cstdio>
//  (useful on consoles; export can then be done via WriteFn/ReadFn callbacks).
//
//  Thread-safety: recording functions can be called from multiple threads
//  (very short spinning lock). Init() and Shutdown() must be called when no
//  other thread is using the library.
// =============================================================================

#ifndef NETWORKLENS_ENABLE
#define NETWORKLENS_ENABLE 1
#endif

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <thread>
#include <vector>

#if defined(_MSC_VER) && (defined(_M_IX86) || defined(_M_X64))
#include <intrin.h>
#endif

namespace nl {

using u8  = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

constexpr u32 kNameLen       = 48;  // max length of an entity name (NUL included)
constexpr u32 kCategoryLen   = 24;  // max length of a category name (NUL included)
constexpr u32 kMessageLen    = 96;  // max length of an alert message (NUL included)
constexpr u32 kFormatVersion = 1;   // binary session format version
constexpr u64 kNeverUs       = ~static_cast<u64>(0);  // "never" (alert cooldown)

// ----------------------------------------------------------------------------
//  Data types (all simple POD structures, memcpy-copyable)
// ----------------------------------------------------------------------------

enum class Direction : u8 { Sent = 0, Received = 1 };

enum class AlertType : u8 {
  BandwidthSpike = 0,  // bandwidth spike on a frame
  SendFrequency  = 1,  // an entity sends too frequently
  HighLatency    = 2,  // a client ping is too high
  HighPacketLoss = 3   // a client packet loss is too high
};

const char* AlertTypeName(AlertType type);

// Timestamped network event (stored in the Ring Buffer).
struct Event {
  u64 timestampUs = 0;  // microseconds since session start
  u32 frame       = 0;  // frame number
  u32 entity      = 0;  // index in entity table
  u32 bytes       = 0;
  Direction direction = Direction::Sent;
};

// Completed frame summary (stored in the frame history).
struct FrameStats {
  u32 frame          = 0;
  u64 timestampUs    = 0;  // frame end instant
  u32 durationUs     = 0;
  u32 bytesSent      = 0;
  u32 bytesReceived  = 0;
  u32 callsSent      = 0;
  u32 callsReceived  = 0;
  u32 topEntity      = 0;  // heaviest entity of the frame
  u32 topEntityBytes = 0;
  float avgPingMs    = 0.0f;
  float maxPingMs    = 0.0f;
  u32 alertCount     = 0;  // alerts raised during this frame
};

struct EntityStats {
  char name[kNameLen]  = {};
  u32  hash            = 0;
  u32  category        = 0;  // index in category table
  u64  sentBytes       = 0;
  u64  recvBytes       = 0;
  u64  sentCalls       = 0;
  u64  recvCalls       = 0;
  u32  frameSentBytes  = 0;  // current frame (reset by FrameMark)
  u32  frameRecvBytes  = 0;
  u32  frameSentCalls  = 0;
  u32  frameRecvCalls  = 0;
  u32  lastFrameBytes  = 0;  // bytes (sent + received) of the last completed frame
  u32  windowSentCalls = 0;  // sends within the frequency measurement window
  float sendsPerSec    = 0.0f;  // last measured send frequency
  u64  lastAlertUs     = kNeverUs;
};

struct CategoryStats {
  char name[kCategoryLen] = {};
  u64  sentBytes      = 0;
  u64  recvBytes      = 0;
  u64  sentCalls      = 0;
  u64  recvCalls      = 0;
  u32  frameSentBytes = 0;
  u32  frameRecvBytes = 0;
  u32  lastFrameBytes = 0;
};

struct PeerStats {
  u32   id             = 0;
  bool  active         = false;
  float pingMs         = 0.0f;
  float jitterMs       = 0.0f;
  float lossPercent    = 0.0f;
  float maxPingMs      = 0.0f;
  u64   lastUpdateUs   = 0;
  u64   lastPingAlertUs = kNeverUs;
  u64   lastLossAlertUs = kNeverUs;
};

struct Alert {
  u64 timestampUs = 0;
  u32 frame       = 0;
  AlertType type  = AlertType::BandwidthSpike;
  u32 subject     = 0;  // entity index (Spike, SendFrequency) or client id (Latency, Loss)
  float value     = 0.0f;
  float threshold = 0.0f;
  char message[kMessageLen] = {};
};

// Entity detail in a given frame (result of GetFrameBreakdown).
struct FrameEntityInfo {
  u32  entity = 0;
  char name[kNameLen] = {};
  u32  sentBytes = 0;
  u32  recvBytes = 0;
  u32  sentCalls = 0;
  u32  recvCalls = 0;
};

struct Totals {
  u64 sentBytes = 0;
  u64 recvBytes = 0;
  u64 sentCalls = 0;
  u64 recvCalls = 0;
};

// ----------------------------------------------------------------------------
//  Configuration
// ----------------------------------------------------------------------------

struct AnomalyConfig {
  // Bandwidth spike: a frame is a spike if (sent + received) exceeds
  // spikeFactor x moving average AND at least spikeMinBytes. 0 = disabled.
  float spikeFactor      = 3.0f;
  u32   spikeMinBytes    = 2048;
  // Absolute byte threshold per frame (0 = disabled).
  u32   maxBytesPerFrame = 0;
  // Maximum send frequency per entity, in sends/second (0 = disabled).
  u32   maxSendsPerSecond = 120;
  // Send frequency measurement window.
  u64   rateWindowUs     = 1000000;
  // Maximum ping / loss per client (0 = disabled).
  float maxPingMs        = 250.0f;
  float maxLossPercent   = 10.0f;
  // Minimum delay between two similar alerts on the same subject.
  u64   cooldownUs       = 1000000;
};

using ClockFn = u64 (*)();                              // microseconds, monotonic
using AlertFn = void (*)(const Alert& alert, void* user);
// Export / import callbacks: must write / read exactly `size` bytes
// and return true on success.
using WriteFn = bool (*)(const void* data, std::size_t size, void* user);
using ReadFn  = bool (*)(void* data, std::size_t size, void* user);

struct Config {
  // FIXED capacities: all memory is reserved at construction time.
  u32 maxEvents     = 65536;  // event Ring Buffer size
  u32 maxFrames     = 2048;   // frame history (~34 s at 60 fps)
  u32 maxEntities   = 1024;   // distinct tracked entities
  u32 maxCategories = 64;
  u32 maxPeers      = 64;
  u32 maxAlerts     = 256;
  AnomalyConfig anomaly;
  ClockFn clock     = nullptr;  // nullptr = std::chrono::steady_clock
  // Called on each alert, INTERNAL LOCK HELD: do not call any NetworkLens
  // function from this callback, and keep it very short.
  AlertFn onAlert   = nullptr;
  void*   userData  = nullptr;
};

// ----------------------------------------------------------------------------
//  Minimal spinlock (std::atomic only)
// ----------------------------------------------------------------------------

// Processor "pause" instruction: lightens spin-wait (hyper-threading,
// power consumption) and avoids hammering memory bus.
inline void CpuRelax() noexcept {
#if defined(_MSC_VER) && (defined(_M_IX86) || defined(_M_X64))
  _mm_pause();
#elif defined(__i386__) || defined(__x86_64__)
  __builtin_ia32_pause();
#elif defined(__aarch64__) || defined(__arm__)
  asm volatile("yield" ::: "memory");
#endif
}

// "Test-and-test-and-set" spinlock: relaxed read + CPU pause, then
// yield if lock remains held (e.g. low-priority holder preempted)
// to avoid burning 100% of a core or stalling the game.
class SpinLock {
 public:
  void lock() noexcept {
    unsigned spins = 0;
    while (flag_.exchange(true, std::memory_order_acquire)) {
      while (flag_.load(std::memory_order_relaxed)) {
        if (++spins < 64) {
          CpuRelax();
        } else {
          std::this_thread::yield();
        }
      }
    }
  }
  void unlock() noexcept { flag_.store(false, std::memory_order_release); }

 private:
  std::atomic<bool> flag_{false};
};

// ----------------------------------------------------------------------------
//  Session: complete collector instance (ring buffers + statistics)
// ----------------------------------------------------------------------------

class Session {
 public:
  explicit Session(const Config& config = Config());
  Session(const Session&) = delete;
  Session& operator=(const Session&) = delete;

  // --- Instrumentation (callable during game loop, zero allocation) ---
  // `entity`   : object name (e.g. "Vehicle_01"), truncated to kNameLen-1 chars.
  // `category` : optional. If nullptr, deduced from name: text before the 1st '_'
  //              ("Vehicle_01" -> "Vehicle"), otherwise "Other". Fixed on first appearance.
  void RecordSent(const char* entity, u32 bytes, const char* category = nullptr);
  void RecordReceived(const char* entity, u32 bytes, const char* category = nullptr);
  void UpdatePeer(u32 peerId, float pingMs, float jitterMs, float lossPercent);
  void RemovePeer(u32 peerId);
  // Marks the end of a frame: closes counters, detects anomalies.
  void FrameMark();

  // --- Control (VCR controls) ---
  // Pause: nothing is recorded anymore, history remains browsable.
  void Pause();
  void Resume();
  bool IsPaused() const;
  void Clear();  // clears data (keeps configuration and pause state)

  // --- Reading (copies, thread-safe) ---
  Config GetConfig() const;
  u32    CurrentFrame() const;  // current frame number
  Totals GetTotals() const;

  u32  FrameCount() const;
  bool GetFrame(u32 index, FrameStats& out) const;  // 0 = oldest frame
  // Copies the last `maxCount` frames, oldest to newest.
  u32  CopyFrames(FrameStats* out, u32 maxCount) const;

  u32 EventCount() const;
  u32 EntityCount() const;
  u32 CopyEntities(EntityStats* out, u32 maxCount) const;  // index in out == entity id
  u32 CategoryCount() const;
  u32 CopyCategories(CategoryStats* out, u32 maxCount) const;
  u32 CopyPeers(PeerStats* out, u32 maxCount) const;  // active clients only
  u32 AlertCount() const;
  u32 CopyAlerts(Alert* out, u32 maxCount) const;  // most recent, chronological order

  // Reconstructs past frame traffic from the Ring Buffer
  // (sorted by descending bytes). Old events overwritten by the Ring
  // Buffer are no longer available: the result may then be empty.
  u32 GetFrameBreakdown(u32 frame, FrameEntityInfo* out, u32 maxCount) const;

  // --- Session export / import ---
  // Export acquires internal lock during write: call Pause() beforehand
  // to avoid blocking the game.
  bool ExportBinary(WriteFn fn, void* user) const;
  bool ExportJson(WriteFn fn, void* user) const;
  // Import replaces ENTIRE session (including capacities) and pauses it.
  // On failure, current session is left intact.
  bool ImportBinary(ReadFn fn, void* user);
#ifndef NETWORKLENS_NO_FILE_IO
  bool ExportBinaryFile(const char* path) const;
  bool ExportJsonFile(const char* path) const;
  bool ImportBinaryFile(const char* path);
#endif

 private:
  struct FrameAccum {
    u32 sentBytes = 0;
    u32 recvBytes = 0;
    u32 sentCalls = 0;
    u32 recvCalls = 0;
  };

  void Setup(const Config& config);
  void ResetState();
  void AdoptFrom(Session& other);
  u64  NowUs() const;
  bool CooldownOk(u64 lastUs, u64 nowUs) const;
  void Record(Direction dir, const char* entity, u32 bytes, const char* category);
  u32  FindOrCreateEntity(const char* name, const char* category);
  u32  FindOrCreateCategory(const char* category, const char* entityName, u32 entityLen);
  void PushAlert(AlertType type, u64 nowUs, u32 subject, float value, float threshold,
                 const char* message);

  Config config_;
  mutable SpinLock lock_;
  bool paused_ = false;

  u64 originUs_          = 0;
  u64 lastFrameUs_       = 0;
  u64 rateWindowStartUs_ = 0;
  u32 currentFrame_      = 0;

  // Current frame accumulators
  u32 frameSentBytes_ = 0;
  u32 frameRecvBytes_ = 0;
  u32 frameSentCalls_ = 0;
  u32 frameRecvCalls_ = 0;

  // Spike detection
  float emaBytes_           = 0.0f;
  bool  emaValid_           = false;
  u64   lastSpikeAlertUs_   = kNeverUs;

  Totals totals_;

  // Ring Buffers (fixed size)
  std::vector<Event>      events_;
  u32 eventHead_ = 0, eventCount_ = 0;
  std::vector<FrameStats> frames_;
  u32 frameHead_ = 0, frameCount_ = 0;
  std::vector<Alert>      alerts_;
  u32 alertHead_ = 0, alertCount_ = 0;

  // Tables
  std::vector<EntityStats>   entities_;
  u32 entityCount_ = 0;
  // Open addressing: 0 = empty, otherwise entity index.
  // WARNING (v0.2): entity deletion is not supported. If RemoveEntity() is ever
  // added, a "tombstone" marker will be needed in this table, otherwise linear
  // probing would stop too early on the emptied slot and "lose" entities inserted
  // after it (see FindOrCreateEntity).
  std::vector<u32>           entityTable_;
  u32 tableMask_ = 0;
  std::vector<CategoryStats> categories_;
  u32 categoryCount_ = 0;
  std::vector<PeerStats>     peers_;

  // Working buffers for GetFrameBreakdown (allocated once)
  mutable std::vector<FrameAccum> scratch_;
  mutable std::vector<u32>        scratchIdx_;
};

// ----------------------------------------------------------------------------
//  Global API (used by NL_* macros). No-op if uninitialized.
// ----------------------------------------------------------------------------

bool     Init(const Config& config = Config());  // false if already initialized
void     Shutdown();
bool     IsInitialized();
Session* GetSession();  // nullptr if uninitialized

void RecordSent(const char* entity, u32 bytes, const char* category = nullptr);
void RecordReceived(const char* entity, u32 bytes, const char* category = nullptr);
void UpdatePeer(u32 peerId, float pingMs, float jitterMs, float lossPercent);
void RemovePeer(u32 peerId);
void FrameMark();
void Pause();
void Resume();

// Integrated HTML viewer (no external files): writes a standalone page that
// opens .nls sessions via drag-and-drop in a browser.
bool WriteViewerHtml(WriteFn fn, void* user);
#ifndef NETWORKLENS_NO_FILE_IO
bool WriteViewerHtmlFile(const char* path);  // e.g. "networklens_viewer.html"
#endif

}  // namespace nl

// ----------------------------------------------------------------------------
//  Instrumentation macros
// ----------------------------------------------------------------------------

#if NETWORKLENS_ENABLE
#define NL_Init(...)           ::nl::Init(__VA_ARGS__)
#define NL_Shutdown()          ::nl::Shutdown()
#define NL_FrameMark()         ::nl::FrameMark()
#define NL_RecordSent(...)     ::nl::RecordSent(__VA_ARGS__)
#define NL_RecordReceived(...) ::nl::RecordReceived(__VA_ARGS__)
#define NL_UpdatePeer(...)     ::nl::UpdatePeer(__VA_ARGS__)
#define NL_RemovePeer(...)     ::nl::RemovePeer(__VA_ARGS__)
#define NL_Pause()             ::nl::Pause()
#define NL_Resume()            ::nl::Resume()
#else
#define NL_Init(...)           ((void)0)
#define NL_Shutdown()          ((void)0)
#define NL_FrameMark()         ((void)0)
#define NL_RecordSent(...)     ((void)0)
#define NL_RecordReceived(...) ((void)0)
#define NL_UpdatePeer(...)     ((void)0)
#define NL_RemovePeer(...)     ((void)0)
#define NL_Pause()             ((void)0)
#define NL_Resume()            ((void)0)
#endif

// ----------------------------------------------------------------------------
//  2. Core implementation (if NETWORKLENS_IMPLEMENTATION)
// ----------------------------------------------------------------------------
#ifdef NETWORKLENS_IMPLEMENTATION
// NetworkLens v0.1.0 - core implementation (see section 1)

#if NETWORKLENS_ENABLE

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <new>

namespace nl {

const char* AlertTypeName(AlertType type) {
  switch (type) {
    case AlertType::BandwidthSpike: return "BandwidthSpike";
    case AlertType::SendFrequency:  return "SendFrequency";
    case AlertType::HighLatency:    return "HighLatency";
    case AlertType::HighPacketLoss: return "HighPacketLoss";
  }
  return "Unknown";
}

// =============================================================================
//  Internal utilities
// =============================================================================
namespace {

// Import validation limits (protects against corrupted files).
constexpr u32 kLimitEvents     = 1u << 22;
constexpr u32 kLimitFrames     = 1u << 20;
constexpr u32 kLimitEntities   = 1u << 16;
constexpr u32 kLimitCategories = 1u << 10;
constexpr u32 kLimitPeers      = 1u << 12;
constexpr u32 kLimitAlerts     = 1u << 16;
constexpr u32 kMaxEntitiesCfg  = 1u << 20;  // avoids hash table overflow

u64 DefaultClock() {
  using namespace std::chrono;
  return static_cast<u64>(
      duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
}

// Length of a C string, bounded to maxLen.
u32 BoundedLen(const char* s, u32 maxLen) {
  u32 n = 0;
  while (n < maxLen && s[n] != '\0') ++n;
  return n;
}

// FNV-1a hash of a name (truncated to kNameLen-1 characters, like storage).
u32 HashName(const char* s, u32& len) {
  len = BoundedLen(s, kNameLen - 1);
  u32 h = 2166136261u;
  for (u32 i = 0; i < len; ++i) {
    h ^= static_cast<u8>(s[i]);
    h *= 16777619u;
  }
  return h;
}

// Truncated copy, always NUL-terminated, remainder of buffer zeroed.
void CopyString(char* dst, u32 cap, const char* src) {
  std::memset(dst, 0, cap);
  if (src == nullptr) return;
  const u32 n = BoundedLen(src, cap - 1);
  std::memcpy(dst, src, n);
}

// Physical position of the i-th element (0 = oldest) of a ring buffer.
u32 RingIndex(u32 head, u32 capacity, u32 count, u32 i) {
  const u64 pos = static_cast<u64>(head) + capacity - count + i;
  return static_cast<u32>(pos % capacity);
}

struct Guard {
  explicit Guard(SpinLock& l) : lock(l) { lock.lock(); }
  ~Guard() { lock.unlock(); }
  Guard(const Guard&) = delete;
  Guard& operator=(const Guard&) = delete;
  SpinLock& lock;
};

// ---- Little-endian binary writer with buffering -----------------------------
class Writer {
 public:
  Writer(WriteFn fn, void* user) : fn_(fn), user_(user) {}
  bool Ok() const { return ok_; }

  void Bytes(const void* data, std::size_t size) {
    const u8* p = static_cast<const u8*>(data);
    while (ok_ && size > 0) {
      const std::size_t room = sizeof(buf_) - used_;
      const std::size_t n = size < room ? size : room;
      std::memcpy(buf_ + used_, p, n);
      used_ += n;
      p += n;
      size -= n;
      if (used_ == sizeof(buf_)) Flush();
    }
  }
  bool Flush() {
    if (ok_ && used_ > 0) ok_ = fn_(buf_, used_, user_);
    used_ = 0;
    return ok_;
  }
  void U8(u8 v) { Bytes(&v, 1); }
  void U32(u32 v) {
    const u8 b[4] = {static_cast<u8>(v), static_cast<u8>(v >> 8), static_cast<u8>(v >> 16),
                     static_cast<u8>(v >> 24)};
    Bytes(b, 4);
  }
  void U64(u64 v) {
    u8 b[8];
    for (int i = 0; i < 8; ++i) b[i] = static_cast<u8>(v >> (8 * i));
    Bytes(b, 8);
  }
  void F32(float f) {
    u32 raw;
    std::memcpy(&raw, &f, sizeof(raw));
    U32(raw);
  }

 private:
  WriteFn fn_;
  void* user_;
  bool ok_ = true;
  u8 buf_[4096];
  std::size_t used_ = 0;
};

// ---- Little-endian binary reader -------------------------------------------
class Reader {
 public:
  Reader(ReadFn fn, void* user) : fn_(fn), user_(user) {}
  bool Ok() const { return ok_; }

  void Bytes(void* dst, std::size_t n) {
    if (ok_ && n > 0 && !fn_(dst, n, user_)) ok_ = false;
  }
  u8 U8() {
    u8 v = 0;
    Bytes(&v, 1);
    return v;
  }
  u32 U32() {
    u8 b[4] = {0, 0, 0, 0};
    Bytes(b, 4);
    return static_cast<u32>(b[0]) | (static_cast<u32>(b[1]) << 8) |
           (static_cast<u32>(b[2]) << 16) | (static_cast<u32>(b[3]) << 24);
  }
  u64 U64() {
    u8 b[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    Bytes(b, 8);
    u64 v = 0;
    for (int i = 7; i >= 0; --i) v = (v << 8) | b[i];
    return v;
  }
  float F32() {
    const u32 raw = U32();
    float f;
    std::memcpy(&f, &raw, sizeof(f));
    return f;
  }

 private:
  ReadFn fn_;
  void* user_;
  bool ok_ = true;
};

// ---- JSON helpers ----------------------------------------------------------------
void Fmt(Writer& w, const char* fmt, ...) {
  char buf[256];
  va_list ap;
  va_start(ap, fmt);
  const int n = std::vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  if (n <= 0) return;
  const std::size_t len = static_cast<std::size_t>(n) < sizeof(buf) ? static_cast<std::size_t>(n)
                                                                    : sizeof(buf) - 1;
  w.Bytes(buf, len);
}

void JsonString(Writer& w, const char* s) {
  w.U8('"');
  for (; *s != '\0'; ++s) {
    const unsigned char c = static_cast<unsigned char>(*s);
    if (c == '"') {
      w.Bytes("\\\"", 2);
    } else if (c == '\\') {
      w.Bytes("\\\\", 2);
    } else if (c < 0x20) {
      Fmt(w, "\\u%04x", static_cast<unsigned>(c));
    } else {
      w.U8(c);
    }
  }
  w.U8('"');
}

float Finite(float v) { return std::isfinite(v) ? v : 0.0f; }

unsigned long long ULL(u64 v) { return static_cast<unsigned long long>(v); }

#ifndef NETWORKLENS_NO_FILE_IO
bool FileWrite(const void* data, std::size_t size, void* user) {
  return std::fwrite(data, 1, size, static_cast<std::FILE*>(user)) == size;
}
bool FileRead(void* data, std::size_t size, void* user) {
  return std::fread(data, 1, size, static_cast<std::FILE*>(user)) == size;
}
#endif

}  // namespace

// =============================================================================
//  Session: construction / state
// =============================================================================

Session::Session(const Config& config) { Setup(config); }

void Session::Setup(const Config& in) {
  config_ = in;
  if (config_.maxEvents < 16) config_.maxEvents = 16;
  if (config_.maxFrames < 2) config_.maxFrames = 2;
  if (config_.maxEntities < 2) config_.maxEntities = 2;
  if (config_.maxEntities > kMaxEntitiesCfg) config_.maxEntities = kMaxEntitiesCfg;
  if (config_.maxCategories < 2) config_.maxCategories = 2;
  if (config_.maxPeers < 1) config_.maxPeers = 1;
  if (config_.maxAlerts < 1) config_.maxAlerts = 1;
  if (config_.clock == nullptr) config_.clock = &DefaultClock;

  // All memory is reserved HERE, never during the game loop.
  events_.assign(config_.maxEvents, Event());
  frames_.assign(config_.maxFrames, FrameStats());
  alerts_.assign(config_.maxAlerts, Alert());
  entities_.assign(config_.maxEntities, EntityStats());
  categories_.assign(config_.maxCategories, CategoryStats());
  peers_.assign(config_.maxPeers, PeerStats());
  scratch_.assign(config_.maxEntities, FrameAccum());
  scratchIdx_.assign(config_.maxEntities, 0u);

  u32 tableSize = 2;
  while (tableSize < config_.maxEntities * 2u) tableSize <<= 1;  // load <= 50%
  entityTable_.assign(tableSize, 0u);
  tableMask_ = tableSize - 1;

  ResetState();
}

void Session::ResetState() {
  std::fill(entityTable_.begin(), entityTable_.end(), 0u);
  eventHead_ = eventCount_ = 0;
  frameHead_ = frameCount_ = 0;
  alertHead_ = alertCount_ = 0;
  currentFrame_ = 0;
  totals_ = Totals();
  frameSentBytes_ = frameRecvBytes_ = frameSentCalls_ = frameRecvCalls_ = 0;
  emaBytes_ = 0.0f;
  emaValid_ = false;
  lastSpikeAlertUs_ = kNeverUs;
  for (PeerStats& p : peers_) p = PeerStats();

  // Reserved entry 0: category "Other" and entity "<overflow>".
  categoryCount_ = 1;
  categories_[0] = CategoryStats();
  CopyString(categories_[0].name, kCategoryLen, "Other");
  entityCount_ = 1;
  entities_[0] = EntityStats();
  CopyString(entities_[0].name, kNameLen, "<overflow>");
  entities_[0].category = 0;

  paused_ = false;
  originUs_ = config_.clock();
  lastFrameUs_ = 0;
  rateWindowStartUs_ = 0;
}

u64 Session::NowUs() const {
  const u64 t = config_.clock();
  return t >= originUs_ ? t - originUs_ : 0;
}

bool Session::CooldownOk(u64 lastUs, u64 nowUs) const {
  return lastUs == kNeverUs || nowUs < lastUs || nowUs - lastUs >= config_.anomaly.cooldownUs;
}

// =============================================================================
//  Instrumentation
// =============================================================================

void Session::RecordSent(const char* entity, u32 bytes, const char* category) {
  Record(Direction::Sent, entity, bytes, category);
}

void Session::RecordReceived(const char* entity, u32 bytes, const char* category) {
  Record(Direction::Received, entity, bytes, category);
}

void Session::Record(Direction dir, const char* entity, u32 bytes, const char* category) {
  Guard guard(lock_);
  if (paused_) return;

  const u32 idx = FindOrCreateEntity(entity, category);
  EntityStats& e = entities_[idx];
  CategoryStats& c = categories_[e.category];

  if (dir == Direction::Sent) {
    e.sentBytes += bytes;
    e.sentCalls += 1;
    e.frameSentBytes += bytes;
    e.frameSentCalls += 1;
    e.windowSentCalls += 1;
    c.sentBytes += bytes;
    c.sentCalls += 1;
    c.frameSentBytes += bytes;
    totals_.sentBytes += bytes;
    totals_.sentCalls += 1;
    frameSentBytes_ += bytes;
    frameSentCalls_ += 1;
  } else {
    e.recvBytes += bytes;
    e.recvCalls += 1;
    e.frameRecvBytes += bytes;
    e.frameRecvCalls += 1;
    c.recvBytes += bytes;
    c.recvCalls += 1;
    c.frameRecvBytes += bytes;
    totals_.recvBytes += bytes;
    totals_.recvCalls += 1;
    frameRecvBytes_ += bytes;
    frameRecvCalls_ += 1;
  }

  Event& ev = events_[eventHead_];
  ev.timestampUs = NowUs();
  ev.frame = currentFrame_;
  ev.entity = idx;
  ev.bytes = bytes;
  ev.direction = dir;
  eventHead_ = (eventHead_ + 1) % static_cast<u32>(events_.size());
  if (eventCount_ < events_.size()) ++eventCount_;
}

// NOTE: open-addressing table WITHOUT deletion (see entityTable_). A future
// RemoveEntity() will require tombstones.
u32 Session::FindOrCreateEntity(const char* name, const char* category) {
  if (name == nullptr) name = "<unnamed>";
  u32 len = 0;
  const u32 h = HashName(name, len);

  u32 slot = h & tableMask_;
  for (;;) {
    const u32 v = entityTable_[slot];
    if (v == 0) break;  // free slot: entity does not exist
    const EntityStats& e = entities_[v];
    if (e.hash == h && e.name[len] == '\0' && std::memcmp(e.name, name, len) == 0) return v;
    slot = (slot + 1) & tableMask_;
  }

  if (entityCount_ >= entities_.size()) return 0;  // table full -> "<overflow>"

  const u32 idx = entityCount_++;
  EntityStats& e = entities_[idx];
  e = EntityStats();
  std::memcpy(e.name, name, len);
  e.name[len] = '\0';
  e.hash = h;
  e.category = FindOrCreateCategory(category, name, len);
  entityTable_[slot] = idx;
  return idx;
}

u32 Session::FindOrCreateCategory(const char* category, const char* entityName, u32 entityLen) {
  const char* c = nullptr;
  u32 clen = 0;
  if (category != nullptr && category[0] != '\0') {
    c = category;
    clen = BoundedLen(category, kCategoryLen - 1);
  } else {
    // Deduction: text before the first '_' of the entity name.
    c = entityName;
    while (clen < entityLen && entityName[clen] != '_') ++clen;
    if (clen == entityLen) clen = 0;  // no '_' -> "Other"
    if (clen > kCategoryLen - 1) clen = kCategoryLen - 1;
  }
  if (clen == 0) return 0;

  for (u32 i = 0; i < categoryCount_; ++i) {
    if (categories_[i].name[clen] == '\0' && std::memcmp(categories_[i].name, c, clen) == 0) {
      return i;
    }
  }
  if (categoryCount_ >= categories_.size()) return 0;

  const u32 idx = categoryCount_++;
  categories_[idx] = CategoryStats();
  std::memcpy(categories_[idx].name, c, clen);
  categories_[idx].name[clen] = '\0';
  return idx;
}

void Session::UpdatePeer(u32 peerId, float pingMs, float jitterMs, float lossPercent) {
  Guard guard(lock_);
  if (paused_) return;

  PeerStats* peer = nullptr;
  PeerStats* freeSlot = nullptr;
  for (PeerStats& p : peers_) {
    if (p.active) {
      if (p.id == peerId) {
        peer = &p;
        break;
      }
    } else if (freeSlot == nullptr) {
      freeSlot = &p;
    }
  }
  if (peer == nullptr) {
    if (freeSlot == nullptr) return;  // table full: update ignored
    peer = freeSlot;
    *peer = PeerStats();
    peer->active = true;
    peer->id = peerId;
  }
  peer->pingMs = Finite(pingMs);
  peer->jitterMs = Finite(jitterMs);
  peer->lossPercent = Finite(lossPercent);
  if (peer->pingMs > peer->maxPingMs) peer->maxPingMs = peer->pingMs;
  peer->lastUpdateUs = NowUs();
}

void Session::RemovePeer(u32 peerId) {
  Guard guard(lock_);
  for (PeerStats& p : peers_) {
    if (p.active && p.id == peerId) {
      p = PeerStats();
      return;
    }
  }
}

void Session::PushAlert(AlertType type, u64 nowUs, u32 subject, float value, float threshold,
                        const char* message) {
  Alert& a = alerts_[alertHead_];
  a = Alert();
  a.timestampUs = nowUs;
  a.frame = currentFrame_;
  a.type = type;
  a.subject = subject;
  a.value = value;
  a.threshold = threshold;
  CopyString(a.message, kMessageLen, message);
  alertHead_ = (alertHead_ + 1) % static_cast<u32>(alerts_.size());
  if (alertCount_ < alerts_.size()) ++alertCount_;
  if (config_.onAlert != nullptr) config_.onAlert(a, config_.userData);
}

// =============================================================================
//  Frame end: closing counters + anomaly detection
// =============================================================================

void Session::FrameMark() {
  Guard guard(lock_);
  if (paused_) return;

  const AnomalyConfig& an = config_.anomaly;
  const u64 now = NowUs();
  char msg[kMessageLen];

  FrameStats fs;
  fs.frame = currentFrame_;
  fs.timestampUs = now;
  const u64 dur = now >= lastFrameUs_ ? now - lastFrameUs_ : 0;
  fs.durationUs = dur > 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<u32>(dur);
  fs.bytesSent = frameSentBytes_;
  fs.bytesReceived = frameRecvBytes_;
  fs.callsSent = frameSentCalls_;
  fs.callsReceived = frameRecvCalls_;

  // --- Entities: top consuming entity, send frequency, reset ---
  const u64 windowDur = now >= rateWindowStartUs_ ? now - rateWindowStartUs_ : 0;
  const bool windowElapsed = an.rateWindowUs > 0 && windowDur >= an.rateWindowUs;

  u32 topIdx = 0;
  u32 topBytes = 0;
  for (u32 i = 0; i < entityCount_; ++i) {
    EntityStats& e = entities_[i];
    const u32 b = e.frameSentBytes + e.frameRecvBytes;
    if (b > topBytes) {
      topBytes = b;
      topIdx = i;
    }
    e.lastFrameBytes = b;
    e.frameSentBytes = e.frameRecvBytes = e.frameSentCalls = e.frameRecvCalls = 0;

    if (windowElapsed) {
      const float rate =
          static_cast<float>(static_cast<double>(e.windowSentCalls) * 1e6 /
                             static_cast<double>(windowDur));
      e.sendsPerSec = rate;
      e.windowSentCalls = 0;
      if (an.maxSendsPerSecond > 0 && rate > static_cast<float>(an.maxSendsPerSecond) &&
          CooldownOk(e.lastAlertUs, now)) {
        std::snprintf(msg, sizeof(msg), "%s sends %.0f msg/s (limit %u)", e.name,
                      static_cast<double>(rate), static_cast<unsigned>(an.maxSendsPerSecond));
        PushAlert(AlertType::SendFrequency, now, i, rate,
                  static_cast<float>(an.maxSendsPerSecond), msg);
        e.lastAlertUs = now;
        ++fs.alertCount;
      }
    }
  }
  if (windowElapsed) rateWindowStartUs_ = now;
  fs.topEntity = topIdx;
  fs.topEntityBytes = topBytes;

  // --- Categories ---
  for (u32 i = 0; i < categoryCount_; ++i) {
    CategoryStats& c = categories_[i];
    c.lastFrameBytes = c.frameSentBytes + c.frameRecvBytes;
    c.frameSentBytes = c.frameRecvBytes = 0;
  }

  // --- Clients: latency stats + alerts ---
  double pingSum = 0.0;
  u32 pingCount = 0;
  float pingMax = 0.0f;
  for (PeerStats& p : peers_) {
    if (!p.active) continue;
    pingSum += static_cast<double>(p.pingMs);
    ++pingCount;
    if (p.pingMs > pingMax) pingMax = p.pingMs;

    if (an.maxPingMs > 0.0f && p.pingMs > an.maxPingMs && CooldownOk(p.lastPingAlertUs, now)) {
      std::snprintf(msg, sizeof(msg), "Client %u ping %.0f ms (limit %.0f ms)",
                    static_cast<unsigned>(p.id), static_cast<double>(p.pingMs),
                    static_cast<double>(an.maxPingMs));
      PushAlert(AlertType::HighLatency, now, p.id, p.pingMs, an.maxPingMs, msg);
      p.lastPingAlertUs = now;
      ++fs.alertCount;
    }
    if (an.maxLossPercent > 0.0f && p.lossPercent > an.maxLossPercent &&
        CooldownOk(p.lastLossAlertUs, now)) {
      std::snprintf(msg, sizeof(msg), "Client %u packet loss %.1f%% (limit %.1f%%)",
                    static_cast<unsigned>(p.id), static_cast<double>(p.lossPercent),
                    static_cast<double>(an.maxLossPercent));
      PushAlert(AlertType::HighPacketLoss, now, p.id, p.lossPercent, an.maxLossPercent, msg);
      p.lastLossAlertUs = now;
      ++fs.alertCount;
    }
  }
  fs.avgPingMs = pingCount > 0 ? static_cast<float>(pingSum / pingCount) : 0.0f;
  fs.maxPingMs = pingMax;

  // --- Bandwidth spike (sent + received) ---
  const float total = static_cast<float>(fs.bytesSent) + static_cast<float>(fs.bytesReceived);
  bool spike = false;
  float threshold = 0.0f;
  if (an.maxBytesPerFrame > 0 && total > static_cast<float>(an.maxBytesPerFrame)) {
    spike = true;
    threshold = static_cast<float>(an.maxBytesPerFrame);
  } else if (an.spikeFactor > 0.0f && emaValid_ && total >= static_cast<float>(an.spikeMinBytes) &&
             total > emaBytes_ * an.spikeFactor) {
    spike = true;
    threshold = emaBytes_ * an.spikeFactor;
  }
  if (spike && CooldownOk(lastSpikeAlertUs_, now)) {
    std::snprintf(msg, sizeof(msg), "Spike: %.7g B/frame (limit %.7g). Top: %.28s",
                  static_cast<double>(total), static_cast<double>(threshold),
                  entities_[topIdx].name);
    PushAlert(AlertType::BandwidthSpike, now, topIdx, total, threshold, msg);
    lastSpikeAlertUs_ = now;
    ++fs.alertCount;
  }
  // Exponential moving average (updated after test).
  if (!emaValid_) {
    emaBytes_ = total;
    emaValid_ = true;
  } else {
    emaBytes_ = emaBytes_ * 0.95f + total * 0.05f;
  }

  // --- Record frame and advance to next ---
  frames_[frameHead_] = fs;
  frameHead_ = (frameHead_ + 1) % static_cast<u32>(frames_.size());
  if (frameCount_ < frames_.size()) ++frameCount_;

  ++currentFrame_;
  frameSentBytes_ = frameRecvBytes_ = frameSentCalls_ = frameRecvCalls_ = 0;
  lastFrameUs_ = now;
}

// =============================================================================
//  Control
// =============================================================================

void Session::Pause() {
  Guard guard(lock_);
  paused_ = true;
}

void Session::Resume() {
  Guard guard(lock_);
  if (!paused_) return;
  paused_ = false;
  // Clean restart: time spent paused must not distort measurements.
  const u64 now = NowUs();
  lastFrameUs_ = now;
  rateWindowStartUs_ = now;
  for (u32 i = 0; i < entityCount_; ++i) entities_[i].windowSentCalls = 0;
}

bool Session::IsPaused() const {
  Guard guard(lock_);
  return paused_;
}

void Session::Clear() {
  Guard guard(lock_);
  const bool wasPaused = paused_;
  ResetState();
  paused_ = wasPaused;
}

// =============================================================================
//  Reading
// =============================================================================

Config Session::GetConfig() const {
  Guard guard(lock_);
  return config_;
}

u32 Session::CurrentFrame() const {
  Guard guard(lock_);
  return currentFrame_;
}

Totals Session::GetTotals() const {
  Guard guard(lock_);
  return totals_;
}

u32 Session::FrameCount() const {
  Guard guard(lock_);
  return frameCount_;
}

bool Session::GetFrame(u32 index, FrameStats& out) const {
  Guard guard(lock_);
  if (index >= frameCount_) return false;
  out = frames_[RingIndex(frameHead_, static_cast<u32>(frames_.size()), frameCount_, index)];
  return true;
}

u32 Session::CopyFrames(FrameStats* out, u32 maxCount) const {
  if (out == nullptr) return 0;
  Guard guard(lock_);
  const u32 n = std::min(maxCount, frameCount_);
  const u32 first = frameCount_ - n;
  const u32 cap = static_cast<u32>(frames_.size());
  for (u32 k = 0; k < n; ++k) out[k] = frames_[RingIndex(frameHead_, cap, frameCount_, first + k)];
  return n;
}

u32 Session::EventCount() const {
  Guard guard(lock_);
  return eventCount_;
}

u32 Session::EntityCount() const {
  Guard guard(lock_);
  return entityCount_;
}

u32 Session::CopyEntities(EntityStats* out, u32 maxCount) const {
  if (out == nullptr) return 0;
  Guard guard(lock_);
  const u32 n = std::min(maxCount, entityCount_);
  for (u32 i = 0; i < n; ++i) out[i] = entities_[i];
  return n;
}

u32 Session::CategoryCount() const {
  Guard guard(lock_);
  return categoryCount_;
}

u32 Session::CopyCategories(CategoryStats* out, u32 maxCount) const {
  if (out == nullptr) return 0;
  Guard guard(lock_);
  const u32 n = std::min(maxCount, categoryCount_);
  for (u32 i = 0; i < n; ++i) out[i] = categories_[i];
  return n;
}

u32 Session::CopyPeers(PeerStats* out, u32 maxCount) const {
  if (out == nullptr) return 0;
  Guard guard(lock_);
  u32 n = 0;
  for (const PeerStats& p : peers_) {
    if (n >= maxCount) break;
    if (p.active) out[n++] = p;
  }
  return n;
}

u32 Session::AlertCount() const {
  Guard guard(lock_);
  return alertCount_;
}

u32 Session::CopyAlerts(Alert* out, u32 maxCount) const {
  if (out == nullptr) return 0;
  Guard guard(lock_);
  const u32 n = std::min(maxCount, alertCount_);
  const u32 first = alertCount_ - n;
  const u32 cap = static_cast<u32>(alerts_.size());
  for (u32 k = 0; k < n; ++k) out[k] = alerts_[RingIndex(alertHead_, cap, alertCount_, first + k)];
  return n;
}

u32 Session::GetFrameBreakdown(u32 frame, FrameEntityInfo* out, u32 maxCount) const {
  if (out == nullptr || maxCount == 0) return 0;
  Guard guard(lock_);

  // Invariant: scratch_ is entirely zeroed between calls.
  const u32 cap = static_cast<u32>(events_.size());
  u32 touched = 0;
  for (u32 i = 0; i < eventCount_; ++i) {
    const Event& ev = events_[RingIndex(eventHead_, cap, eventCount_, i)];
    // No early "break": if the frame counter overflows (uint32_t, ~2.2 years
    // at 60 fps) or if an imported session has non-sequential numbers, order
    // is no longer guaranteed. The Ring Buffer is bounded, complete traversal remains fast.
    if (ev.frame != frame || ev.entity >= scratch_.size()) continue;
    FrameAccum& a = scratch_[ev.entity];
    if (a.sentCalls == 0 && a.recvCalls == 0) scratchIdx_[touched++] = ev.entity;
    if (ev.direction == Direction::Sent) {
      a.sentBytes += ev.bytes;
      a.sentCalls += 1;
    } else {
      a.recvBytes += ev.bytes;
      a.recvCalls += 1;
    }
  }

  std::sort(scratchIdx_.begin(), scratchIdx_.begin() + touched, [this](u32 x, u32 y) {
    const u64 bx = static_cast<u64>(scratch_[x].sentBytes) + scratch_[x].recvBytes;
    const u64 by = static_cast<u64>(scratch_[y].sentBytes) + scratch_[y].recvBytes;
    if (bx != by) return bx > by;
    return x < y;
  });

  const u32 n = std::min(maxCount, touched);
  for (u32 k = 0; k < n; ++k) {
    const u32 idx = scratchIdx_[k];
    FrameEntityInfo& info = out[k];
    info = FrameEntityInfo();
    info.entity = idx;
    if (idx < entityCount_) CopyString(info.name, kNameLen, entities_[idx].name);
    info.sentBytes = scratch_[idx].sentBytes;
    info.recvBytes = scratch_[idx].recvBytes;
    info.sentCalls = scratch_[idx].sentCalls;
    info.recvCalls = scratch_[idx].recvCalls;
  }
  for (u32 k = 0; k < touched; ++k) scratch_[scratchIdx_[k]] = FrameAccum();  // reset to zero
  return n;
}

// =============================================================================
//  Binary export (format "NLS1", little-endian, see ImportBinary)
// =============================================================================

bool Session::ExportBinary(WriteFn fn, void* user) const {
  if (fn == nullptr) return false;
  Guard guard(lock_);
  Writer w(fn, user);

  w.Bytes("NLS1", 4);
  w.U32(kFormatVersion);
  w.U32(static_cast<u32>(events_.size()));
  w.U32(static_cast<u32>(frames_.size()));
  w.U32(static_cast<u32>(entities_.size()));
  w.U32(static_cast<u32>(categories_.size()));
  w.U32(static_cast<u32>(peers_.size()));
  w.U32(static_cast<u32>(alerts_.size()));
  w.U32(currentFrame_);
  w.U32(categoryCount_);
  w.U32(entityCount_);
  w.U32(frameCount_);
  w.U32(eventCount_);
  w.U32(alertCount_);
  w.U64(totals_.sentBytes);
  w.U64(totals_.recvBytes);
  w.U64(totals_.sentCalls);
  w.U64(totals_.recvCalls);

  for (u32 i = 0; i < categoryCount_; ++i) {
    const CategoryStats& c = categories_[i];
    w.Bytes(c.name, kCategoryLen);
    w.U64(c.sentBytes);
    w.U64(c.recvBytes);
    w.U64(c.sentCalls);
    w.U64(c.recvCalls);
    w.U32(c.lastFrameBytes);
  }
  for (u32 i = 0; i < entityCount_; ++i) {
    const EntityStats& e = entities_[i];
    w.Bytes(e.name, kNameLen);
    w.U32(e.category);
    w.U64(e.sentBytes);
    w.U64(e.recvBytes);
    w.U64(e.sentCalls);
    w.U64(e.recvCalls);
    w.U32(e.lastFrameBytes);
    w.F32(e.sendsPerSec);
  }
  const u32 frameCap = static_cast<u32>(frames_.size());
  for (u32 i = 0; i < frameCount_; ++i) {
    const FrameStats& f = frames_[RingIndex(frameHead_, frameCap, frameCount_, i)];
    w.U32(f.frame);
    w.U64(f.timestampUs);
    w.U32(f.durationUs);
    w.U32(f.bytesSent);
    w.U32(f.bytesReceived);
    w.U32(f.callsSent);
    w.U32(f.callsReceived);
    w.U32(f.topEntity);
    w.U32(f.topEntityBytes);
    w.F32(f.avgPingMs);
    w.F32(f.maxPingMs);
    w.U32(f.alertCount);
  }
  const u32 eventCap = static_cast<u32>(events_.size());
  for (u32 i = 0; i < eventCount_; ++i) {
    const Event& ev = events_[RingIndex(eventHead_, eventCap, eventCount_, i)];
    w.U64(ev.timestampUs);
    w.U32(ev.frame);
    w.U32(ev.entity);
    w.U32(ev.bytes);
    w.U8(static_cast<u8>(ev.direction));
  }
  const u32 alertCap = static_cast<u32>(alerts_.size());
  for (u32 i = 0; i < alertCount_; ++i) {
    const Alert& a = alerts_[RingIndex(alertHead_, alertCap, alertCount_, i)];
    w.U64(a.timestampUs);
    w.U32(a.frame);
    w.U8(static_cast<u8>(a.type));
    w.U32(a.subject);
    w.F32(a.value);
    w.F32(a.threshold);
    w.Bytes(a.message, kMessageLen);
  }
  return w.Flush();
}

// =============================================================================
//  Binary import: read into temporary session, then atomic swap
// =============================================================================

bool Session::ImportBinary(ReadFn fn, void* user) {
  if (fn == nullptr) return false;
  Reader r(fn, user);

  char magic[4] = {0, 0, 0, 0};
  r.Bytes(magic, 4);
  if (!r.Ok() || std::memcmp(magic, "NLS1", 4) != 0) return false;
  if (r.U32() != kFormatVersion || !r.Ok()) return false;

  Config c = GetConfig();  // keep clock, callbacks, and anomaly thresholds
  c.maxEvents = r.U32();
  c.maxFrames = r.U32();
  c.maxEntities = r.U32();
  c.maxCategories = r.U32();
  c.maxPeers = r.U32();
  c.maxAlerts = r.U32();
  const u32 currentFrame = r.U32();
  const u32 catCount = r.U32();
  const u32 entCount = r.U32();
  const u32 frameCount = r.U32();
  const u32 eventCount = r.U32();
  const u32 alertCount = r.U32();
  if (!r.Ok()) return false;

  // Size validation BEFORE any allocation.
  if (c.maxEvents < 16 || c.maxEvents > kLimitEvents) return false;
  if (c.maxFrames < 2 || c.maxFrames > kLimitFrames) return false;
  if (c.maxEntities < 2 || c.maxEntities > kLimitEntities) return false;
  if (c.maxCategories < 2 || c.maxCategories > kLimitCategories) return false;
  if (c.maxPeers < 1 || c.maxPeers > kLimitPeers) return false;
  if (c.maxAlerts < 1 || c.maxAlerts > kLimitAlerts) return false;
  if (catCount < 1 || catCount > c.maxCategories) return false;
  if (entCount < 1 || entCount > c.maxEntities) return false;
  if (frameCount > c.maxFrames || eventCount > c.maxEvents || alertCount > c.maxAlerts) {
    return false;
  }

  Session tmp(c);
  tmp.currentFrame_ = currentFrame;
  tmp.totals_.sentBytes = r.U64();
  tmp.totals_.recvBytes = r.U64();
  tmp.totals_.sentCalls = r.U64();
  tmp.totals_.recvCalls = r.U64();

  for (u32 i = 0; i < catCount; ++i) {
    CategoryStats& cs = tmp.categories_[i];
    cs = CategoryStats();
    r.Bytes(cs.name, kCategoryLen);
    cs.name[kCategoryLen - 1] = '\0';
    cs.sentBytes = r.U64();
    cs.recvBytes = r.U64();
    cs.sentCalls = r.U64();
    cs.recvCalls = r.U64();
    cs.lastFrameBytes = r.U32();
  }
  tmp.categoryCount_ = catCount;

  for (u32 i = 0; i < entCount; ++i) {
    EntityStats& e = tmp.entities_[i];
    e = EntityStats();
    r.Bytes(e.name, kNameLen);
    e.name[kNameLen - 1] = '\0';
    e.category = r.U32();
    e.sentBytes = r.U64();
    e.recvBytes = r.U64();
    e.sentCalls = r.U64();
    e.recvCalls = r.U64();
    e.lastFrameBytes = r.U32();
    e.sendsPerSec = r.F32();
    if (!r.Ok() || e.category >= catCount) return false;
  }
  tmp.entityCount_ = entCount;
  // Hash table reconstruction (entity 0 = "<overflow>", never searched by name).
  for (u32 i = 1; i < entCount; ++i) {
    u32 len = 0;
    tmp.entities_[i].hash = HashName(tmp.entities_[i].name, len);
    u32 slot = tmp.entities_[i].hash & tmp.tableMask_;
    while (tmp.entityTable_[slot] != 0) slot = (slot + 1) & tmp.tableMask_;
    tmp.entityTable_[slot] = i;
  }

  for (u32 i = 0; i < frameCount; ++i) {
    FrameStats& f = tmp.frames_[i];
    f.frame = r.U32();
    f.timestampUs = r.U64();
    f.durationUs = r.U32();
    f.bytesSent = r.U32();
    f.bytesReceived = r.U32();
    f.callsSent = r.U32();
    f.callsReceived = r.U32();
    f.topEntity = r.U32();
    f.topEntityBytes = r.U32();
    f.avgPingMs = r.F32();
    f.maxPingMs = r.F32();
    f.alertCount = r.U32();
    if (!r.Ok() || f.topEntity >= entCount) return false;
  }
  tmp.frameCount_ = frameCount;
  tmp.frameHead_ = frameCount % c.maxFrames;

  for (u32 i = 0; i < eventCount; ++i) {
    Event& ev = tmp.events_[i];
    ev.timestampUs = r.U64();
    ev.frame = r.U32();
    ev.entity = r.U32();
    ev.bytes = r.U32();
    const u8 dir = r.U8();
    if (!r.Ok() || ev.entity >= entCount || dir > 1) return false;
    ev.direction = static_cast<Direction>(dir);
  }
  tmp.eventCount_ = eventCount;
  tmp.eventHead_ = eventCount % c.maxEvents;

  for (u32 i = 0; i < alertCount; ++i) {
    Alert& a = tmp.alerts_[i];
    a = Alert();
    a.timestampUs = r.U64();
    a.frame = r.U32();
    const u8 type = r.U8();
    a.subject = r.U32();
    a.value = r.F32();
    a.threshold = r.F32();
    r.Bytes(a.message, kMessageLen);
    a.message[kMessageLen - 1] = '\0';
    if (!r.Ok() || type > static_cast<u8>(AlertType::HighPacketLoss)) return false;
    a.type = static_cast<AlertType>(type);
  }
  tmp.alertCount_ = alertCount;
  tmp.alertHead_ = alertCount % c.maxAlerts;

  if (!r.Ok()) return false;

  // Imported session is paused; clock resumes after the last frame.
  const u64 lastTs = frameCount > 0 ? tmp.frames_[frameCount - 1].timestampUs : 0;
  const u64 clockNow = tmp.config_.clock();
  tmp.originUs_ = clockNow >= lastTs ? clockNow - lastTs : 0;
  tmp.lastFrameUs_ = lastTs;
  tmp.rateWindowStartUs_ = lastTs;
  tmp.paused_ = true;

  Guard guard(lock_);
  AdoptFrom(tmp);
  return true;
}

// Takes ownership of temporary session state (called with lock held).
void Session::AdoptFrom(Session& o) {
  config_ = o.config_;
  paused_ = o.paused_;
  originUs_ = o.originUs_;
  lastFrameUs_ = o.lastFrameUs_;
  rateWindowStartUs_ = o.rateWindowStartUs_;
  currentFrame_ = o.currentFrame_;
  frameSentBytes_ = o.frameSentBytes_;
  frameRecvBytes_ = o.frameRecvBytes_;
  frameSentCalls_ = o.frameSentCalls_;
  frameRecvCalls_ = o.frameRecvCalls_;
  emaBytes_ = o.emaBytes_;
  emaValid_ = o.emaValid_;
  lastSpikeAlertUs_ = o.lastSpikeAlertUs_;
  totals_ = o.totals_;

  events_.swap(o.events_);
  eventHead_ = o.eventHead_;
  eventCount_ = o.eventCount_;
  frames_.swap(o.frames_);
  frameHead_ = o.frameHead_;
  frameCount_ = o.frameCount_;
  alerts_.swap(o.alerts_);
  alertHead_ = o.alertHead_;
  alertCount_ = o.alertCount_;

  entities_.swap(o.entities_);
  entityCount_ = o.entityCount_;
  entityTable_.swap(o.entityTable_);
  tableMask_ = o.tableMask_;
  categories_.swap(o.categories_);
  categoryCount_ = o.categoryCount_;
  peers_.swap(o.peers_);
  scratch_.swap(o.scratch_);
  scratchIdx_.swap(o.scratchIdx_);
}

// =============================================================================
//  JSON export
// =============================================================================

bool Session::ExportJson(WriteFn fn, void* user) const {
  if (fn == nullptr) return false;
  Guard guard(lock_);
  Writer w(fn, user);

  Fmt(w, "{\"format\":\"networklens-session\",\"version\":%u,\"currentFrame\":%u,\n",
      static_cast<unsigned>(kFormatVersion), static_cast<unsigned>(currentFrame_));
  Fmt(w, "\"totals\":{\"sentBytes\":%llu,\"recvBytes\":%llu,\"sentCalls\":%llu,\"recvCalls\":%llu},\n",
      ULL(totals_.sentBytes), ULL(totals_.recvBytes), ULL(totals_.sentCalls),
      ULL(totals_.recvCalls));

  Fmt(w, "\"categories\":[");
  for (u32 i = 0; i < categoryCount_; ++i) {
    const CategoryStats& c = categories_[i];
    Fmt(w, "%s\n{\"id\":%u,\"name\":", i == 0 ? "" : ",", static_cast<unsigned>(i));
    JsonString(w, c.name);
    Fmt(w, ",\"sentBytes\":%llu,\"recvBytes\":%llu,\"sentCalls\":%llu,\"recvCalls\":%llu}",
        ULL(c.sentBytes), ULL(c.recvBytes), ULL(c.sentCalls), ULL(c.recvCalls));
  }
  Fmt(w, "],\n\"entities\":[");
  for (u32 i = 0; i < entityCount_; ++i) {
    const EntityStats& e = entities_[i];
    Fmt(w, "%s\n{\"id\":%u,\"name\":", i == 0 ? "" : ",", static_cast<unsigned>(i));
    JsonString(w, e.name);
    Fmt(w,
        ",\"category\":%u,\"sentBytes\":%llu,\"recvBytes\":%llu,\"sentCalls\":%llu,"
        "\"recvCalls\":%llu,\"sendsPerSec\":%.2f}",
        static_cast<unsigned>(e.category), ULL(e.sentBytes), ULL(e.recvBytes), ULL(e.sentCalls),
        ULL(e.recvCalls), static_cast<double>(Finite(e.sendsPerSec)));
  }
  Fmt(w, "],\n\"frames\":[");
  const u32 frameCap = static_cast<u32>(frames_.size());
  for (u32 i = 0; i < frameCount_; ++i) {
    const FrameStats& f = frames_[RingIndex(frameHead_, frameCap, frameCount_, i)];
    Fmt(w,
        "%s\n{\"frame\":%u,\"t\":%llu,\"durationUs\":%u,\"bytesSent\":%u,\"bytesRecv\":%u,"
        "\"callsSent\":%u,\"callsRecv\":%u,\"topEntity\":%u,\"topEntityBytes\":%u,"
        "\"avgPingMs\":%.2f,\"maxPingMs\":%.2f,\"alerts\":%u}",
        i == 0 ? "" : ",", static_cast<unsigned>(f.frame), ULL(f.timestampUs),
        static_cast<unsigned>(f.durationUs), static_cast<unsigned>(f.bytesSent),
        static_cast<unsigned>(f.bytesReceived), static_cast<unsigned>(f.callsSent),
        static_cast<unsigned>(f.callsReceived), static_cast<unsigned>(f.topEntity),
        static_cast<unsigned>(f.topEntityBytes), static_cast<double>(Finite(f.avgPingMs)),
        static_cast<double>(Finite(f.maxPingMs)), static_cast<unsigned>(f.alertCount));
  }
  // Events: [t_us, frame, entity, bytes, direction(0=sent,1=received)]
  Fmt(w, "],\n\"events\":[");
  const u32 eventCap = static_cast<u32>(events_.size());
  for (u32 i = 0; i < eventCount_; ++i) {
    const Event& ev = events_[RingIndex(eventHead_, eventCap, eventCount_, i)];
    Fmt(w, "%s[%llu,%u,%u,%u,%u]", i == 0 ? "\n" : ",\n", ULL(ev.timestampUs),
        static_cast<unsigned>(ev.frame), static_cast<unsigned>(ev.entity),
        static_cast<unsigned>(ev.bytes), static_cast<unsigned>(ev.direction));
  }
  Fmt(w, "],\n\"alerts\":[");
  const u32 alertCap = static_cast<u32>(alerts_.size());
  for (u32 i = 0; i < alertCount_; ++i) {
    const Alert& a = alerts_[RingIndex(alertHead_, alertCap, alertCount_, i)];
    Fmt(w, "%s\n{\"t\":%llu,\"frame\":%u,\"type\":\"%s\",\"subject\":%u,\"value\":%.2f,"
           "\"threshold\":%.2f,\"message\":",
        i == 0 ? "" : ",", ULL(a.timestampUs), static_cast<unsigned>(a.frame),
        AlertTypeName(a.type), static_cast<unsigned>(a.subject),
        static_cast<double>(Finite(a.value)), static_cast<double>(Finite(a.threshold)));
    JsonString(w, a.message);
    w.U8('}');
  }
  Fmt(w, "]\n}\n");
  return w.Flush();
}

// =============================================================================
//  File-based export / import (optional)
// =============================================================================
#ifndef NETWORKLENS_NO_FILE_IO

bool Session::ExportBinaryFile(const char* path) const {
  if (path == nullptr) return false;
  std::FILE* f = std::fopen(path, "wb");
  if (f == nullptr) return false;
  const bool ok = ExportBinary(&FileWrite, f);
  const bool closed = std::fclose(f) == 0;
  return ok && closed;
}

bool Session::ExportJsonFile(const char* path) const {
  if (path == nullptr) return false;
  std::FILE* f = std::fopen(path, "wb");
  if (f == nullptr) return false;
  const bool ok = ExportJson(&FileWrite, f);
  const bool closed = std::fclose(f) == 0;
  return ok && closed;
}

bool Session::ImportBinaryFile(const char* path) {
  if (path == nullptr) return false;
  std::FILE* f = std::fopen(path, "rb");
  if (f == nullptr) return false;
  const bool ok = ImportBinary(&FileRead, f);
  std::fclose(f);
  return ok;
}

#endif  // NETWORKLENS_NO_FILE_IO

// =============================================================================
//  Global API
// =============================================================================
namespace {
std::atomic<Session*> g_session{nullptr};
}

bool Init(const Config& config) {
  if (g_session.load(std::memory_order_acquire) != nullptr) return false;
  Session* s = new (std::nothrow) Session(config);  // single allocation: on initialization
  if (s == nullptr) return false;
  g_session.store(s, std::memory_order_release);
  return true;
}

void Shutdown() {
  Session* s = g_session.exchange(nullptr, std::memory_order_acq_rel);
  delete s;
}

bool IsInitialized() { return g_session.load(std::memory_order_acquire) != nullptr; }

Session* GetSession() { return g_session.load(std::memory_order_acquire); }

void RecordSent(const char* entity, u32 bytes, const char* category) {
  if (Session* s = GetSession()) s->RecordSent(entity, bytes, category);
}
void RecordReceived(const char* entity, u32 bytes, const char* category) {
  if (Session* s = GetSession()) s->RecordReceived(entity, bytes, category);
}
void UpdatePeer(u32 peerId, float pingMs, float jitterMs, float lossPercent) {
  if (Session* s = GetSession()) s->UpdatePeer(peerId, pingMs, jitterMs, lossPercent);
}
void RemovePeer(u32 peerId) {
  if (Session* s = GetSession()) s->RemovePeer(peerId);
}
void FrameMark() {
  if (Session* s = GetSession()) s->FrameMark();
}
void Pause() {
  if (Session* s = GetSession()) s->Pause();
}
void Resume() {
  if (Session* s = GetSession()) s->Resume();
}

// ---- Embedded HTML viewer (no external files) ----------------------------------
namespace {
const char* const kViewerChunks[] = {
    R"NLV(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>NetworkLens Viewer</title>
<meta name="viewport" content="width=device-width, initial-scale=1">
<style>
:root{
  --bg:#f4f5f7;--surf:#fff;--line:#d6dae1;--line2:#e8ebef;--ink:#1c2330;--mute:#5a6575;
  --acc:#1f5fa8;--accbg:#e8f0fa;--sent:#3b76b4;--recv:#a8bfd9;--bad:#b3372a;--badbg:#fbeeec;--hover:#f0f3f7;
  --font:system-ui,-apple-system,"Segoe UI",Roboto,"Helvetica Neue",Arial,sans-serif;
  --mono:ui-monospace,SFMono-Regular,Menlo,Consolas,"Liberation Mono",monospace;
  color-scheme:light;
}
@media (prefers-color-scheme:dark){:root{
  --bg:#13161b;--surf:#1a1e25;--line:#2c333d;--line2:#232932;--ink:#e2e6ec;--mute:#97a1ae;
  --acc:#6ea8ea;--accbg:#1f2c3d;--sent:#4a83c2;--recv:#35506f;--bad:#f0786a;--badbg:#32201f;--hover:#212731;
  color-scheme:dark}}
*{box-sizing:border-box}
html,body{margin:0}
body{background:var(--bg);color:var(--ink);font:14px/1.45 var(--font);min-height:100vh;display:flex;flex-direction:column}
[hidden]{display:none!important}
button,select,input{font:inherit;color:inherit}
button{cursor:pointer}
:focus-visible{outline:2px solid var(--acc);outline-offset:1px}

/* top bar */
.top{display:flex;align-items:center;gap:14px;padding:10px 20px;background:var(--surf);border-bottom:1px solid var(--line)}
.brand{font-weight:600;font-size:15px;white-space:nowrap}
.brand small{font-weight:400;color:var(--mute);margin-left:6px;font-size:13px}
.fname{color:var(--mute);font-family:var(--mono);font-size:12px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;min-width:0}
.grow{flex:1}
.btn{height:30px;padding:0 12px;border:1px solid var(--line);background:var(--surf);border-radius:4px;display:inline-flex;align-items:center;gap:6px}
.btn:hover{background:var(--hover)}
.btn.pri{background:var(--acc);border-color:var(--acc);color:#fff}
.btn.pri:hover{filter:brightness(1.08)}
.btn.ico{width:30px;padding:0;justify-content:center}
.seg{display:inline-flex;border:1px solid var(--line);border-radius:4px;overflow:hidden}
.seg button{border:0;background:var(--surf);height:28px;padding:0 10px;color:var(--mute)}
.seg button+button{border-left:1px solid var(--line)}
.seg button[aria-pressed=true]{background:var(--accbg);color:var(--acc);font-weight:600}

.wrap{width:100%;max-width:1280px;margin:0 auto;padding:16px 20px 28px;flex:1}
.err{background:var(--badbg);color:var(--bad);border:1px solid var(--bad);border-radius:4px;padding:8px 12px;margin-bottom:12px}

/* start screen */
.start{max-width:640px;margin:48px auto 0}
.start h1{font-size:22px;font-weight:600;margin:0 0 6px}
.start p{color:var(--mute);margin:0 0 18px;max-width:56ch}
.dz{border:1px dashed var(--line);border-radius:6px;background:var(--surf);padding:28px 20px;text-align:center;margin-bottom:26px}
.dz p{margin:0 0 12px;max-width:none}
.start h3{font-size:13px;font-weight:600;margin:0 0 6px}
pre{margin:0;background:var(--surf);border:1px solid var(--line);border-radius:4px;padding:10px 12px;font:12.5px/1.55 var(--mono);overflow-x:auto}

/* panels */
.panel{background:var(--surf);border:1px solid var(--line);border-radius:4px;margin-bottom:14px;min-width:0}
.ph{display:flex;align-items:center;gap:10px;flex-wrap:wrap;padding:9px 14px;border-bottom:1px solid var(--line)}
.ph h2{margin:0;font-size:14px;font-weight:600}
.ph .sub{color:var(--mute);font-size:13px}
.pb{padding:12px 14px}
.cols{display:grid;grid-template-columns:minmax(0,1.15fr) minmax(0,1fr);gap:14px}
.cols .panel{margin-bottom:0}
.cols{margin-bottom:14px}
@media (max-width:900px){.cols{grid-template-columns:minmax(0,1fr)}}

/* summary */
.sum{display:flex;flex-wrap:wrap;background:var(--surf);border:1px solid var(--line);border-radius:4px;margin-bottom:14px}
.stat{flex:1 1 140px;padding:10px 16px;border-right:1px solid var(--line2)}
.stat:last-child{border-right:0}
.stat span{display:block;color:var(--mute);font-size:12px}
.stat b{font-size:16px;font-weight:600;font-variant-numeric:tabular-nums}
.stat em{font-style:normal;color:var(--mute);font-size:12px;margin-left:4px}

/* chart */
.tools{display:flex;align-items:center;gap:8px;flex-wrap:wrap;margin-left:auto}
select{height:30px;border:1px solid var(--line);border-radius:4px;background:var(--surf);padding:0 8px}
.stepper{display:inline-flex;align-items:center;gap:4px}
.stepper output{min-width:92px;text-align:center;font-variant-numeric:tabular-nums}
.cw{position:relative}
canvas{display:block;width:100%;height:250px;cursor:crosshair;touch-action:none}
.tip{position:absolute;pointer-events:none;background:var(--ink);color:var(--surf);font-size:12px;line-height:1.35;padding:5px 8px;border-radius:3px;white-space:nowrap;z-index:2}
.leg{display:flex;flex-wrap:wrap;gap:16px;align-items:center;color:var(--mute);font-size:12px;padding:0 14px 10px}
.leg i{display:inline-block;width:10px;height:10px;border-radius:2px;margin-right:6px;vertical-align:-1px}
.leg .hint{margin-left:auto}

/* tables */
.scroll{overflow:auto;max-height:340px}
table{border-collapse:collapse;width:100%;font-size:13px}
th,td{padding:5px 12px;border-bottom:1px solid var(--line2);text-align:right;white-space:nowrap;font-variant-numeric:tabular-nums}
th:first-child,td:first-child,th.l,td.l{text-align:left}
thead th{position:sticky;top:0;background:var(--surf);color:var(--mute);font-weight:500;font-size:12px;border-bottom:1px solid var(--line);z-index:1}
th button{border:0;background:none;padding:0;color:inherit;font-weight:inherit}
th button:hover{color:var(--ink)}
th[aria-sort] button{color:var(--ink)}
tbody tr:hover{background:var(--hover)}
td.n{font-family:var(--mono);font-size:12.5px}
tr.tot td{font-weight:600;border-top:1px solid var(--line)}
td.w{white-space:normal;min-width:220px}
tr.sel{background:var(--accbg)}
tr.go{cursor:pointer}
tr.off{color:var(--mute);cursor:default}
.dot{display:inline-block;width:7px;height:7px;border-radius:50%;background:var(--bad);margin-right:7px}
.bad{color:var(--bad)}
.empty{color:var(--mute);padding:14px}
.note{color:var(--mute);font-size:12px;padding:8px 14px}
.find{height:30px;border:1px solid var(--line);border-radius:4px;background:var(--surf);padding:0 10px;width:260px;max-width:100%;margin-left:auto}

.foot{color:var(--mute);font-size:12px;padding:0 20px 16px;max-width:1280px;margin:0 auto;width:100%;display:flex;gap:14px;flex-wrap:wrap}
.over{position:fixed;inset:0;background:color-mix(in srgb,var(--bg) 82%,transparent);display:flex;align-items:center;justify-content:center;z-index:10;pointer-events:none}
.over div{border:2px dashed var(--acc);border-radius:8px;padding:28px 40px;background:var(--surf);color:var(--acc);font-size:16px;font-weight:600}
@media (max-width:600px){.top{flex-wrap:wrap;padding:10px 12px}.wrap{padding:12px}.fname{order:9;flex-basis:100%}.find{width:100%}}
</style>
</head>
<body>

<header class="top">
  <div class="brand">NetworkLens<small>Viewer</small></div>
  <div class="fname" id="fname"></div>
  <div class="grow"></div>
)NLV",
    R"NLV(  <div class="seg" role="group" aria-label="Language / Langue">
    <button type="button" data-lang="en" aria-pressed="false">EN</button>
    <button type="button" data-lang="fr" aria-pressed="false">FR</button>
  </div>
  <button type="button" class="btn" id="openBtn" data-i="open"></button>
  <input type="file" id="file" accept=".nls" hidden>
</header>

<div class="wrap">
  <div class="err" id="err" role="alert" hidden></div>

  <section class="start" id="start">
    <h1 data-i="startTitle"></h1>
    <p data-i="startText"></p>
    <div class="dz">
      <p data-i="dropHere"></p>
      <button type="button" class="btn pri" id="openBtn2" data-i="choose"></button>
    </div>
    <h3 data-i="howTo"></h3>
    <pre>NL_Init();
NL_RecordSent("Vehicle_01", bytes);   // &#8230;
NL_FrameMark();
nl::GetSession()-&gt;ExportBinaryFile("session.nls");</pre>
  </section>

  <main id="app" hidden>
    <div class="sum" id="sum"></div>

    <section class="panel">
      <div class="ph">
        <h2 id="chartTitle"></h2>
        <div class="tools">
          <select id="metric" aria-label="Metric"></select>
          <button type="button" class="btn" id="peak" data-i="peak"></button>
          <div class="stepper">
            <button type="button" class="btn ico" id="prev" aria-label="Previous">&#9664;</button>
            <output id="curOut" aria-live="polite"></output>
            <button type="button" class="btn ico" id="next" aria-label="Next">&#9654;</button>
          </div>
        </div>
      </div>
      <div class="cw" id="cw"><canvas id="chart"></canvas><div class="tip" id="tip" hidden></div></div>
      <div class="leg" id="leg"></div>
    </section>

    <div class="cols">
      <section class="panel">
        <div class="ph"><h2 id="frameTitle"></h2><span class="sub" id="frameSub"></span></div>
        <div class="scroll" id="brk"></div>
      </section>
      <section class="panel">
        <div class="ph"><h2 id="alertTitle"></h2></div>
        <div class="scroll" id="alerts"></div>
      </section>
    </div>

    <section class="panel">
      <div class="ph">
        <h2 data-i="entities"></h2><span class="sub" id="entCount"></span>
        <input type="search" class="find" id="find" autocomplete="off">
      </div>
      <div class="scroll" id="ents" style="max-height:420px"></div>
    </section>
  </main>
</div>

<footer class="foot"><span id="footFmt"></span><span data-i="local"></span></footer>
<div class="over" id="over" hidden><div data-i="dropOver"></div></div>

<script>
"use strict";
var $ = function (id) { return document.getElementById(id); };

/* ================= Texts (EN + FR) ================= */
var TXT = {
  en: {
    open: "Open file\u2026", choose: "Choose a file\u2026",
    startTitle: "Open a NetworkLens session",
    startText: "Inspect a play session\u2019s network traffic: volume per frame, chattiest entities, alerts. The file is read locally; nothing is uploaded.",
    dropHere: "Drop a .nls file on this page",
    howTo: "Creating a file from your game", dropOver: "Drop the file to open it",
    local: "Data is processed locally in your browser.",
    peak: "Busiest frame", prev: "Previous frame", next: "Next frame",
    mBytes: "Bytes per frame", mMsgs: "Messages per frame", mPing: "Ping (ms)", metric: "Metric",
    sent: "Sent", recv: "Received", avgPing: "Average ping", maxPing: "Max ping", alertMark: "Alert",
    hint: "Click or drag on the chart to pick a frame. Arrow keys \u2190 \u2192 step one frame (Shift: \u00d710).",
    sDuration: "Duration", sFrames: "Frames", sSent: "Sent", sRecv: "Received", sEnt: "Entities", sAlerts: "Alerts",
    msg: "{n} msg", frameN: "Frame {n}", frameCur: "Frame {n}", frameSub: "at {t} s \u00b7 {d} ms long \u00b7 {b}",
    cEntity: "Entity", cSent: "Sent", cRecv: "Received", cMsgs: "Msgs", cFrame: "Frame", cType: "Type", cDetail: "Detail",
    cCat: "Category", cMsgS: "Msgs sent", cMsgR: "Msgs received", cRate: "Sends/s", cAlerts: "Alerts", total: "Total",
    noEv: "No events kept for this frame: the ring buffer has overwritten the oldest ones.",
    moreRows: "{n} more rows not shown.",
    alertsT: "Alerts ({n})", noAlerts: "No alerts in this session.", offHist: "Frame no longer in history",
    t0: "Bandwidth spike", t1: "High send frequency", t2: "High latency", t3: "Packet loss",
    d0: "{v} per frame (limit {l}) \u2014 top: {e}", d1: "{e} sends {v} msg/s (limit {l})",
    d2: "Client {e}: ping {v} ms (limit {l} ms)", d3: "Client {e}: loss {v}% (limit {l}%)",
    entities: "Entities", findPh: "Filter by name or category\u2026", shown: "{a} of {b}", noMatch: "No entity matches.",
    overflow: "(overflow)", tipFrame: "Frame {n}",
    eSig: "This is not a NetworkLens session file (NLS1 signature missing).",
    eVer: "Format v{v} is newer than this viewer (v{k}). Use the viewer shipped with your NetworkLens version.",
    eTrunc: "File is truncated or corrupted.", eRead: "Could not read the file.", eBig: "File too large (500 MB maximum)."
  },
  fr: {
    open: "Ouvrir un fichier\u2026", choose: "Choisir un fichier\u2026",
    startTitle: "Ouvrez une session NetworkLens",
    startText: "Analysez le trafic r\u00e9seau d\u2019une partie : volume par image, entit\u00e9s les plus bavardes, alertes. Le fichier est lu localement ; rien n\u2019est envoy\u00e9 sur le r\u00e9seau.",
    dropHere: "Glissez un fichier .nls sur cette page",
    howTo: "Cr\u00e9er un fichier depuis votre jeu", dropOver: "D\u00e9posez le fichier pour l\u2019ouvrir",
    local: "Donn\u00e9es trait\u00e9es localement dans votre navigateur.",
    peak: "Image la plus charg\u00e9e", prev: "Image pr\u00e9c\u00e9dente", next: "Image suivante",
    mBytes: "Octets par image", mMsgs: "Messages par image", mPing: "Ping (ms)", metric: "Mesure",
    sent: "Envoy\u00e9", recv: "Re\u00e7u", avgPing: "Ping moyen", maxPing: "Ping maximal", alertMark: "Alerte",
    hint: "Cliquez ou glissez sur le graphique pour choisir une image. Fl\u00e8ches \u2190 \u2192 : image par image (Maj : \u00d710).",
    sDuration: "Dur\u00e9e", sFrames: "Images", sSent: "Envoy\u00e9", sRecv: "Re\u00e7u", sEnt: "Entit\u00e9s", sAlerts: "Alertes",
    msg: "{n} msg", frameN: "Image {n}", frameCur: "Image {n}", frameSub: "\u00e0 {t} s \u00b7 dur\u00e9e {d} ms \u00b7 {b}",
    cEntity: "Entit\u00e9", cSent: "Envoy\u00e9", cRecv: "Re\u00e7u", cMsgs: "Msg", cFrame: "Image", cType: "Type", cDetail: "D\u00e9tail",
    cCat: "Cat\u00e9gorie", cMsgS: "Msg envoy\u00e9s", cMsgR: "Msg re\u00e7us", cRate: "Envois/s", cAlerts: "Alertes", total: "Total",
    noEv: "Aucun \u00e9v\u00e8nement conserv\u00e9 pour cette image : le tampon circulaire a \u00e9cras\u00e9 les plus anciens.",
    moreRows: "{n} lignes non affich\u00e9es.",
)NLV",
    R"NLV(    alertsT: "Alertes ({n})", noAlerts: "Aucune alerte dans cette session.", offHist: "Image absente de l\u2019historique",
    t0: "Pic de bande passante", t1: "Fr\u00e9quence d\u2019envoi \u00e9lev\u00e9e", t2: "Latence \u00e9lev\u00e9e", t3: "Perte de paquets",
    d0: "{v} par image (limite {l}) \u2014 principal : {e}", d1: "{e} envoie {v} msg/s (limite {l})",
    d2: "Client {e} : ping {v} ms (limite {l} ms)", d3: "Client {e} : perte {v} % (limite {l} %)",
    entities: "Entit\u00e9s", findPh: "Filtrer par nom ou cat\u00e9gorie\u2026", shown: "{a} sur {b}", noMatch: "Aucune entit\u00e9 ne correspond.",
    overflow: "(d\u00e9bordement)", tipFrame: "Image {n}",
    eSig: "Ce fichier n\u2019est pas une session NetworkLens (signature NLS1 absente).",
    eVer: "Format v{v} plus r\u00e9cent que ce viewer (v{k}). Utilisez le viewer fourni avec votre version de NetworkLens.",
    eTrunc: "Fichier tronqu\u00e9 ou corrompu.", eRead: "Lecture du fichier impossible.", eBig: "Fichier trop volumineux (500 Mo maximum)."
  }
};
var lang = "en", nf0, nf2, S = null, curErr = null;
var cursor = 0, hover = -1, metric = "bytes", sortKey = "sent", sortDir = -1, filterText = "", P = null;

function t(key, v) {
  var s = (TXT[lang][key] != null ? TXT[lang][key] : key);
  if (v) for (var k in v) s = s.split("{" + k + "}").join(v[k]);
  return s;
}
function N(x) { return nf0.format(x); }
function D(x) { return nf2.format(x); }
function fmtB(n) {
  var u = lang === "fr" ? ["o", "Ko", "Mo", "Go", "To"] : ["B", "KB", "MB", "GB", "TB"], i = 0;
  while (n >= 1024 && i < u.length - 1) { n /= 1024; i++; }
  return (i === 0 ? N(n) : D(n)) + " " + u[i];
}
function esc(s) { return String(s).replace(/[&<>"']/g, function (c) { return { "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" }[c]; }); }

/* ================= NLS1 Decoding (little-endian) =================
   uint64 are read as Number: exact up to 2^53-1 (~9 PB / ~285 years in µs). */
var KNOWN_VERSION = 1;
function fail(key, vars) { var e = new Error(key); e.key = key; e.vars = vars; throw e; }

function parse(buf) {
  var dv = new DataView(buf), u8 = new Uint8Array(buf), p = 0, dec = new TextDecoder();
  function need(n) { if (p + n > buf.byteLength) fail("eTrunc"); }
  function U8() { need(1); return dv.getUint8(p++); }
  function U32() { need(4); var v = dv.getUint32(p, true); p += 4; return v; }
  function U64() { need(8); var v = Number(dv.getBigUint64(p, true)); p += 8; return v > Number.MAX_SAFE_INTEGER ? Number.MAX_SAFE_INTEGER : v; }
  function F32() { need(4); var v = dv.getFloat32(p, true); p += 4; return isFinite(v) ? v : 0; }
  function STR(n) { need(n); var e = 0; while (e < n && u8[p + e]) e++; var s = dec.decode(u8.subarray(p, p + e)); p += n; return s; }

  if (buf.byteLength < 8 || STR(4) !== "NLS1") fail("eSig");
  var version = U32();
  if (version < 1) fail("eSig");
  if (version > KNOWN_VERSION) fail("eVer", { v: version, k: KNOWN_VERSION });
  for (var i = 0; i < 6; i++) U32();
  var h = { cur: U32(), nCat: U32(), nEnt: U32(), nFrames: U32(), nEv: U32(), nAl: U32() };
  var totals = { sent: U64(), recv: U64(), sc: U64(), rc: U64() };
  // Expected size: rejects truncated files before any loops.
  var expect = p + h.nCat * 60 + h.nEnt * 92 + h.nFrames * 52 + h.nEv * 21 + h.nAl * 121;
  if (expect > buf.byteLength) fail("eTrunc");

  var cats = [], ents = [], frames = [], alerts = [];
  for (i = 0; i < h.nCat; i++) cats.push({ name: STR(24), sent: U64(), recv: U64(), sc: U64(), rc: U64(), last: U32() });
  for (i = 0; i < h.nEnt; i++) ents.push({ id: i, name: STR(48), cat: U32(), sent: U64(), recv: U64(), sc: U64(), rc: U64(), last: U32(), rate: F32(), alerts: 0 });
  for (i = 0; i < h.nFrames; i++) frames.push({ frame: U32(), t: U64(), dur: U32(), sent: U32(), recv: U32(), sc: U32(), rc: U32(), top: U32(), topB: U32(), ping: F32(), maxPing: F32(), al: U32() });
  var evT = new Float64Array(h.nEv), evF = new Uint32Array(h.nEv), evE = new Uint32Array(h.nEv), evB = new Uint32Array(h.nEv), evD = new Uint8Array(h.nEv);
  for (i = 0; i < h.nEv; i++) { evT[i] = U64(); evF[i] = U32(); evE[i] = U32(); evB[i] = U32(); evD[i] = U8(); }
  for (i = 0; i < h.nAl; i++) alerts.push({ t: U64(), frame: U32(), type: Math.min(3, U8()), subject: U32(), value: F32(), thr: F32(), msg: STR(96) });

  var byFrame = new Map(), alertFrames = new Set(), evBy = new Map();
  frames.forEach(function (f, k) { byFrame.set(f.frame, k); });
  alerts.forEach(function (a) {
    alertFrames.add(a.frame);
    if ((a.type === 0 || a.type === 1) && ents[a.subject]) ents[a.subject].alerts++;
  });
  for (i = 0; i < h.nEv; i++) { var l = evBy.get(evF[i]); if (!l) evBy.set(evF[i], l = []); l.push(i); }
  return { version: version, h: h, totals: totals, cats: cats, ents: ents, frames: frames, alerts: alerts,
           ev: { f: evF, e: evE, b: evB, d: evD }, evBy: evBy, byFrame: byFrame, alertFrames: alertFrames };
}

/* ================= Loading ================= */
function showErr(key, vars) {
  curErr = key ? { key: key, vars: vars } : null;
  var el = $("err");
  el.hidden = !curErr;
  if (curErr) el.textContent = t(curErr.key, curErr.vars);
}

function load(buf, name) {
  var next;
  try { next = parse(buf); }
  catch (e) { if (e && e.key) showErr(e.key, e.vars); else showErr("eRead"); return; }
  showErr(null);
  S = next; S.name = name;
  $("start").hidden = true; $("app").hidden = false;
  $("fname").textContent = name; $("fname").title = name;
  // Initial frame: first bandwidth spike present in history, otherwise busiest frame
  var first = null;
  for (var i = 0; i < S.alerts.length; i++) if (S.alerts[i].type === 0 && S.byFrame.has(S.alerts[i].frame)) { first = S.alerts[i]; break; }
  cursor = first ? S.byFrame.get(first.frame) : peakIndex();
  hover = -1; filterText = ""; $("find").value = "";
  renderAll();
}
function peakIndex() {
  var best = 0, bv = -1;
  for (var i = 0; i < S.frames.length; i++) { var v = S.frames[i].sent + S.frames[i].recv; if (v > bv) { bv = v; best = i; } }
  return best;
}
function readFile(f) {
  if (!f) return;
  if (f.size > 500 * 1048576) { showErr("eBig"); return; }
  var r = new FileReader();
  r.onload = function () { load(r.result, f.name); };
  r.onerror = function () { showErr("eRead"); };
  r.readAsArrayBuffer(f);
}

/* ================= Rendering ================= */
function setLang(l) {
  lang = l;
  try { localStorage.setItem("nl-lang", l); } catch (e) {}
  document.documentElement.lang = l;
  nf0 = new Intl.NumberFormat(l, { maximumFractionDigits: 0 });
  nf2 = new Intl.NumberFormat(l, { maximumFractionDigits: 2 });
  var b = document.querySelectorAll("[data-lang]");
  for (var i = 0; i < b.length; i++) b[i].setAttribute("aria-pressed", b[i].dataset.lang === l ? "true" : "false");
  var n = document.querySelectorAll("[data-i]");
  for (i = 0; i < n.length; i++) n[i].textContent = t(n[i].dataset.i);
  $("find").placeholder = t("findPh");
  $("find").setAttribute("aria-label", t("findPh"));
  $("metric").setAttribute("aria-label", t("metric"));
)NLV",
    R"NLV(  $("prev").setAttribute("aria-label", t("prev")); $("next").setAttribute("aria-label", t("next"));
  var m = $("metric"), keep = metric;
  m.innerHTML = '<option value="bytes">' + t("mBytes") + '</option><option value="msgs">' + t("mMsgs") + '</option><option value="ping">' + t("mPing") + "</option>";
  m.value = keep;
  if (curErr) showErr(curErr.key, curErr.vars);
  if (S) renderAll();
}

function renderAll() { renderSummary(); renderAlerts(); renderEnts(); renderFrame(); drawChart(); }
function renderFrame() { renderDetail(); updateCursorUi(); }

function renderSummary() {
  var T = S.totals, F = S.frames, secs = F.length ? F[F.length - 1].t / 1e6 : 0;
  var items = [
    [t("sDuration"), D(secs) + " s", ""], [t("sFrames"), N(F.length), ""],
    [t("sSent"), fmtB(T.sent), t("msg", { n: N(T.sc) })], [t("sRecv"), fmtB(T.recv), t("msg", { n: N(T.rc) })],
    [t("sEnt"), N(Math.max(0, S.ents.length - 1)), ""], [t("sAlerts"), N(S.alerts.length), ""]
  ];
  $("sum").innerHTML = items.map(function (c) {
    return '<div class="stat"><span>' + c[0] + "</span><b>" + c[1] + "</b>" + (c[2] ? "<em>" + c[2] + "</em>" : "") + "</div>";
  }).join("");
  $("footFmt").textContent = "NetworkLens Viewer \u00b7 format NLS" + S.version;
}

function updateCursorUi() {
  var f = S.frames[cursor];
  $("chartTitle").textContent = t(metric === "bytes" ? "mBytes" : metric === "msgs" ? "mMsgs" : "mPing");
  $("curOut").textContent = f ? t("frameCur", { n: f.frame }) : "\u2014";
  $("prev").disabled = cursor <= 0; $("next").disabled = cursor >= S.frames.length - 1;
  var rows = document.querySelectorAll("#alerts tr.go");
  for (var i = 0; i < rows.length; i++) rows[i].classList.toggle("sel", f && S.alerts[+rows[i].dataset.i].frame === f.frame);
}

function renderDetail() {
  var f = S.frames[cursor], box = $("brk");
  if (!f) { $("frameTitle").textContent = t("frameN", { n: "\u2014" }); $("frameSub").textContent = ""; box.innerHTML = ""; return; }
  $("frameTitle").textContent = t("frameN", { n: f.frame });
  $("frameSub").textContent = t("frameSub", { t: D(f.t / 1e6), d: D(f.dur / 1000), b: fmtB(f.sent + f.recv) });
  var idx = S.evBy.get(f.frame) || [], acc = new Map(), E = S.ev;
  for (var k = 0; k < idx.length; k++) {
    var j = idx[k], a = acc.get(E.e[j]);
    if (!a) acc.set(E.e[j], a = { sb: 0, sc: 0, rb: 0, rc: 0 });
    if (E.d[j] === 0) { a.sb += E.b[j]; a.sc++; } else { a.rb += E.b[j]; a.rc++; }
  }
  if (!acc.size) { box.innerHTML = '<div class="empty">' + t("noEv") + "</div>"; return; }
  var rows = Array.from(acc), tot = { sb: 0, sc: 0, rb: 0, rc: 0 };
  rows.sort(function (x, y) { return (y[1].sb + y[1].rb) - (x[1].sb + x[1].rb) || x[0] - y[0]; });
  rows.forEach(function (r) { tot.sb += r[1].sb; tot.sc += r[1].sc; tot.rb += r[1].rb; tot.rc += r[1].rc; });
  var LIM = 200, html = "<table><thead><tr><th>" + t("cEntity") + "</th><th>" + t("cSent") + "</th><th>" + t("cMsgs") + "</th><th>" + t("cRecv") + "</th><th>" + t("cMsgs") + "</th></tr></thead><tbody>";
  rows.slice(0, LIM).forEach(function (r) {
    var a = r[1], e = S.ents[r[0]];
    html += '<tr><td class="n">' + esc(e ? entName(e) : "#" + r[0]) + "</td><td>" + N(a.sb) + "</td><td>" + N(a.sc) + "</td><td>" + N(a.rb) + "</td><td>" + N(a.rc) + "</td></tr>";
  });
  html += '<tr class="tot"><td>' + t("total") + "</td><td>" + N(tot.sb) + "</td><td>" + N(tot.sc) + "</td><td>" + N(tot.rb) + "</td><td>" + N(tot.rc) + "</td></tr></tbody></table>";
  if (rows.length > LIM) html += '<div class="note">' + t("moreRows", { n: N(rows.length - LIM) }) + "</div>";
  box.innerHTML = html;
}
function entName(e) { return e.id === 0 ? t("overflow") : e.name; }

function alertDetail(a) {
  var e = S.ents[a.subject], name = e ? entName(e) : "#" + a.subject;
  if (a.type === 0) return t("d0", { v: fmtB(a.value), l: fmtB(a.thr), e: esc(name) });
  if (a.type === 1) return t("d1", { e: esc(name), v: D(a.value), l: D(a.thr) });
  if (a.type === 2) return t("d2", { e: a.subject, v: D(a.value), l: D(a.thr) });
  return t("d3", { e: a.subject, v: D(a.value), l: D(a.thr) });
}
function renderAlerts() {
  $("alertTitle").textContent = t("alertsT", { n: N(S.alerts.length) });
  if (!S.alerts.length) { $("alerts").innerHTML = '<div class="empty">' + t("noAlerts") + "</div>"; return; }
  var html = "<table><thead><tr><th>" + t("cFrame") + "</th><th class=\"l\">" + t("cType") + "</th><th class=\"l\">" + t("cDetail") + "</th></tr></thead><tbody>";
  S.alerts.forEach(function (a, i) {
    var ok = S.byFrame.has(a.frame);
    html += '<tr class="' + (ok ? "go" : "off") + '" data-i="' + i + '"' + (ok ? "" : ' title="' + t("offHist") + '"') + "><td>" + N(a.frame) +
            '</td><td class="l"><span class="dot"></span>' + t("t" + a.type) + '</td><td class="l w">' + alertDetail(a) + "</td></tr>";
  });
  $("alerts").innerHTML = html + "</tbody></table>";
}

function renderEnts() {
  var cols = [["name", "cEntity", "l"], ["cat", "cCat", "l"], ["sent", "cSent"], ["recv", "cRecv"], ["sc", "cMsgS"], ["rc", "cMsgR"], ["rate", "cRate"], ["alerts", "cAlerts"]];
  var q = filterText.trim().toLowerCase();
  var list = S.ents.filter(function (e) { return e.id !== 0 || e.sent + e.recv > 0; });
  var tot = list.length;
  if (q) list = list.filter(function (e) { return (e.name + " " + catName(e)).toLowerCase().indexOf(q) >= 0; });
  var val = function (e) { return sortKey === "name" ? e.name.toLowerCase() : sortKey === "cat" ? catName(e).toLowerCase() : e[sortKey]; };
  list.sort(function (a, b) { var x = val(a), y = val(b); return (x > y ? 1 : x < y ? -1 : 0) * sortDir || a.id - b.id; });
  $("entCount").textContent = t("shown", { a: N(list.length), b: N(tot) });
  if (!list.length) { $("ents").innerHTML = '<div class="empty">' + t("noMatch") + "</div>"; return; }
  var LIM = 500;
  var html = "<table><thead><tr>" + cols.map(function (c) {
    var on = sortKey === c[0];
    return '<th class="' + (c[2] || "") + '"' + (on ? ' aria-sort="' + (sortDir < 0 ? "descending" : "ascending") + '"' : "") + '><button type="button" data-k="' + c[0] + '">' + t(c[1]) + (on ? (sortDir < 0 ? " \u25BE" : " \u25B4") : "") + "</button></th>";
  }).join("") + "</tr></thead><tbody>";
  list.slice(0, LIM).forEach(function (e) {
    html += "<tr><td class=\"n\">" + esc(entName(e)) + '</td><td class="l">' + esc(catName(e)) + "</td><td>" + fmtB(e.sent) + "</td><td>" + fmtB(e.recv) + "</td><td>" + N(e.sc) + "</td><td>" + N(e.rc) + "</td><td>" + D(e.rate) + "</td><td" + (e.alerts ? ' class="bad"' : "") + ">" + N(e.alerts) + "</td></tr>";
  });
  html += "</tbody></table>";
  if (list.length > LIM) html += '<div class="note">' + t("moreRows", { n: N(list.length - LIM) }) + "</div>";
  $("ents").innerHTML = html;
}
function catName(e) { var c = S.cats[e.cat]; return c ? c.name : ""; }

/* ================= Chart ================= */
function series(f) {
  return metric === "bytes" ? [f.sent, f.recv] : metric === "msgs" ? [f.sc, f.rc] : [f.ping, f.maxPing];
}
function drawChart() {
)NLV",
    R"NLV(  var cv = $("chart");
  if (!S || $("app").hidden) return;
  var W = cv.clientWidth, H = cv.clientHeight;
  if (!W || !H) return;
  var dpr = window.devicePixelRatio || 1;
  cv.width = Math.round(W * dpr); cv.height = Math.round(H * dpr);
  var g = cv.getContext("2d");
  g.setTransform(dpr, 0, 0, dpr, 0, 0); g.clearRect(0, 0, W, H);
  var css = getComputedStyle(document.documentElement);
  var col = function (n) { return css.getPropertyValue(n).trim(); };
  var F = S.frames, n = F.length, ping = metric === "ping";
  var L = 60, R = 12, T = 18, B = 24, pw = W - L - R, ph = H - T - B;
  P = { L: L, T: T, pw: pw, ph: ph, n: n };
  g.font = "11px " + col("--font");

  var mx = 0, i, s;
  for (i = 0; i < n; i++) { s = series(F[i]); mx = Math.max(mx, ping ? Math.max(s[0], s[1]) : s[0] + s[1]); }
  // "Round" scale: step 1/2/5 x 10^k, at most 5 intervals (readable ticks: 0, 1, 2, 3...).
  var u = 1;
  if (metric === "bytes" && mx >= 1024) u = Math.pow(1024, Math.floor(Math.log(mx) / Math.log(1024)));
  var mv = Math.max(mx / u, metric === "bytes" || metric === "msgs" ? 4 : 1), e10 = Math.pow(10, Math.floor(Math.log10(mv / 5)));
  var step = [1, 2, 5, 10].map(function (m) { return m * e10; }).filter(function (v) { return mv / v <= 5; })[0];
  var intervals = Math.ceil(mv / step - 1e-9), nm = intervals * step * u;
  var tickLab = function (v) { return metric === "bytes" ? fmtB(v) : D(v); };

  g.textAlign = "right"; g.textBaseline = "middle";
  for (var k = 0; k <= intervals; k++) {
    var y = Math.round(T + ph - ph * k / intervals) + 0.5;
    g.strokeStyle = k === 0 ? col("--mute") : col("--line2"); g.lineWidth = 1;
    g.beginPath(); g.moveTo(L, y); g.lineTo(L + pw, y); g.stroke();
    g.fillStyle = col("--mute"); g.fillText(tickLab(nm * k / intervals), L - 8, y);
  }
  if (!n) return;
  var bw = pw / n, xc = function (i) { return L + (i + 0.5) * bw; };

  // Chosen frame: background stripe
  g.fillStyle = col("--accbg"); g.fillRect(L + cursor * bw - Math.max(0, (3 - bw) / 2), T, Math.max(bw, 3), ph);

  if (ping) {
    var line = function (idx, color, dash) {
      g.beginPath(); g.strokeStyle = color; g.lineWidth = 1.5; g.setLineDash(dash);
      for (var i = 0; i < n; i++) { var x = xc(i), y = T + ph - ph * Math.min(series(F[i])[idx], nm) / nm; if (i) g.lineTo(x, y); else g.moveTo(x, y); }
      g.stroke(); g.setLineDash([]);
    };
    line(1, col("--mute"), [4, 3]); line(0, col("--sent"), []);
  } else if (bw >= 3) {
    for (i = 0; i < n; i++) {
      s = series(F[i]);
      var x0 = L + i * bw + 0.5, w = bw - 1, ha = ph * s[0] / nm, hb = ph * s[1] / nm;
      g.fillStyle = col("--sent"); g.fillRect(x0, T + ph - ha, w, ha);
      g.fillStyle = col("--recv"); g.fillRect(x0, T + ph - ha - hb, w, hb);
    }
  } else {   // many frames: keep maximum per pixel column (peaks are never lost)
    var cw = Math.max(1, Math.floor(pw)), ca = new Float64Array(cw), cb = new Float64Array(cw);
    for (i = 0; i < n; i++) {
      s = series(F[i]); var c = Math.min(cw - 1, Math.floor(i * cw / n));
      if (s[0] + s[1] > ca[c] + cb[c]) { ca[c] = s[0]; cb[c] = s[1]; }
    }
    for (c = 0; c < cw; c++) {
      var a2 = ph * ca[c] / nm, b2 = ph * cb[c] / nm;
      g.fillStyle = col("--sent"); g.fillRect(L + c, T + ph - a2, 1, a2);
      g.fillStyle = col("--recv"); g.fillRect(L + c, T + ph - a2 - b2, 1, b2);
    }
  }
  // Alert markers
  g.fillStyle = col("--bad");
  for (i = 0; i < n; i++) if (S.alertFrames.has(F[i].frame)) {
    var xm = xc(i); g.beginPath(); g.moveTo(xm - 4, 3); g.lineTo(xm + 4, 3); g.lineTo(xm, 11); g.closePath(); g.fill();
  }
  // Cursor and hover
  g.fillStyle = col("--acc"); g.fillRect(Math.round(xc(cursor)) - 1, T, 2, ph);
  if (hover >= 0 && hover !== cursor) { g.fillStyle = col("--mute"); g.fillRect(Math.round(xc(hover)), T, 1, ph); }
  // X axis
  g.fillStyle = col("--mute"); g.textBaseline = "top";
  var ticks = Math.min(6, n);
  for (k = 0; k < ticks; k++) {
    var ii = ticks === 1 ? 0 : Math.round(k * (n - 1) / (ticks - 1));
    g.textAlign = k === 0 ? "left" : k === ticks - 1 ? "right" : "center";
    var tx = k === 0 ? L : k === ticks - 1 ? L + pw : xc(ii);
    g.fillText(N(F[ii].frame), tx, H - B + 7);
  }
  var lg = '<span><i style="background:' + col("--sent") + '"></i>' + t(ping ? "avgPing" : "sent") + '</span><span><i style="background:' + (ping ? col("--mute") : col("--recv")) + '"></i>' + t(ping ? "maxPing" : "recv") + '</span><span><i style="background:' + col("--bad") + ';border-radius:0;clip-path:polygon(0 0,100% 0,50% 100%)"></i>' + t("alertMark") + '</span><span class="hint">' + t("hint") + "</span>";
  $("leg").innerHTML = lg;
}

function frameAt(ev) {
  if (!P || !P.n) return -1;
  var r = $("chart").getBoundingClientRect();
  return Math.min(P.n - 1, Math.max(0, Math.floor((ev.clientX - r.left - P.L) / P.pw * P.n)));
}
function select(i) {
  if (!S || !S.frames.length) return;
  i = Math.min(S.frames.length - 1, Math.max(0, i));
  if (i === cursor) return;
  cursor = i; renderFrame(); drawChart();
}
function showTip(i, ev) {
  var tip = $("tip");
  if (i < 0 || !S) { tip.hidden = true; return; }
  var f = S.frames[i], s = series(f), l1;
  if (metric === "bytes") l1 = t("sent") + " " + fmtB(s[0]) + " \u00b7 " + t("recv") + " " + fmtB(s[1]);
  else if (metric === "msgs") l1 = t("sent") + " " + N(s[0]) + " \u00b7 " + t("recv") + " " + N(s[1]);
  else l1 = t("avgPing") + " " + D(s[0]) + " ms \u00b7 " + t("maxPing") + " " + D(s[1]) + " ms";
  tip.innerHTML = "<b>" + t("tipFrame", { n: N(f.frame) }) + "</b><br>" + l1;
  tip.hidden = false;
  var r = $("cw").getBoundingClientRect(), x = ev.clientX - r.left + 14;
  if (x + tip.offsetWidth > r.width) x = ev.clientX - r.left - tip.offsetWidth - 14;
  tip.style.left = Math.max(0, x) + "px"; tip.style.top = "6px";
}

/* ================= Events ================= */
var dragging = false;
$("chart").addEventListener("pointerdown", function (e) {
  if (!S) return; dragging = true;
  try { $("chart").setPointerCapture(e.pointerId); } catch (x) {}
  select(frameAt(e));
});
$("chart").addEventListener("pointermove", function (e) {
  if (!S) return;
  var i = frameAt(e);
  if (dragging) select(i);
  if (i !== hover) { hover = i; drawChart(); }
  showTip(i, e);
});
$("chart").addEventListener("pointerup", function () { dragging = false; });
$("chart").addEventListener("pointercancel", function () { dragging = false; });
$("chart").addEventListener("pointerleave", function () { hover = -1; $("tip").hidden = true; if (S) drawChart(); });
$("prev").addEventListener("click", function () { select(cursor - 1); });
$("next").addEventListener("click", function () { select(cursor + 1); });
$("peak").addEventListener("click", function () { if (S && S.frames.length) select(peakIndex()); });
$("metric").addEventListener("change", function (e) { metric = e.target.value; updateCursorUi(); drawChart(); });
)NLV",
    R"NLV($("find").addEventListener("input", function (e) { filterText = e.target.value; if (S) renderEnts(); });
$("alerts").addEventListener("click", function (e) {
  var tr = e.target.closest("tr.go"); if (!tr || !S) return;
  var a = S.alerts[+tr.dataset.i]; if (a && S.byFrame.has(a.frame)) select(S.byFrame.get(a.frame));
});
$("ents").addEventListener("click", function (e) {
  var b = e.target.closest("button[data-k]"); if (!b || !S) return;
  var k = b.dataset.k; sortDir = sortKey === k ? -sortDir : (k === "name" || k === "cat" ? 1 : -1); sortKey = k; renderEnts();
});
window.addEventListener("keydown", function (e) {
  if (!S || e.ctrlKey || e.metaKey || e.altKey) return;
  var tg = e.target && e.target.tagName;
  if (tg === "INPUT" || tg === "SELECT" || tg === "TEXTAREA") return;
  var step = e.shiftKey ? 10 : 1;
  if (e.key === "ArrowLeft") select(cursor - step);
  else if (e.key === "ArrowRight") select(cursor + step);
  else if (e.key === "Home") select(0);
  else if (e.key === "End") select(S.frames.length - 1);
  else return;
  e.preventDefault();
});
if (window.ResizeObserver) new ResizeObserver(function () { drawChart(); }).observe($("cw")); else window.addEventListener("resize", drawChart);
if (window.matchMedia) { var mq = matchMedia("(prefers-color-scheme: dark)"); var rd = function () { drawChart(); }; if (mq.addEventListener) mq.addEventListener("change", rd); }

function pickFile() { $("file").click(); }
$("openBtn").addEventListener("click", pickFile);
$("openBtn2").addEventListener("click", pickFile);
$("file").addEventListener("change", function (e) { readFile(e.target.files[0]); e.target.value = ""; });
document.querySelector(".seg").addEventListener("click", function (e) {
  var b = e.target.closest("[data-lang]"); if (b) setLang(b.dataset.lang);
});

/* Drag and drop: browser NEVER leaves the page (preventDefault globally). */
var depth = 0;
function hasFiles(e) { var ty = e.dataTransfer && e.dataTransfer.types; return !!ty && Array.prototype.indexOf.call(ty, "Files") >= 0; }
document.addEventListener("dragenter", function (e) { e.preventDefault(); if (hasFiles(e)) { depth++; $("over").hidden = false; } });
document.addEventListener("dragover", function (e) { e.preventDefault(); if (e.dataTransfer) e.dataTransfer.dropEffect = hasFiles(e) ? "copy" : "none"; });
document.addEventListener("dragleave", function (e) { e.preventDefault(); depth = Math.max(0, depth - 1); if (!depth) $("over").hidden = true; });
document.addEventListener("drop", function (e) {
  e.preventDefault(); depth = 0; $("over").hidden = true;
  var f = e.dataTransfer && e.dataTransfer.files && e.dataTransfer.files[0];
  if (f) readFile(f);
});

/* ================= Startup ================= */
(function () {
  var l = null;
  try { l = localStorage.getItem("nl-lang"); } catch (e) {}
  if (l !== "en" && l !== "fr") l = /^fr/i.test(navigator.language || "") ? "fr" : "en";
  setLang(l);
})();
</script>
</body>
</html>

)NLV"
};
}  // namespace

bool WriteViewerHtml(WriteFn fn, void* user) {
  if (fn == nullptr) return false;
  for (const char* part : kViewerChunks) {
    if (!fn(part, std::strlen(part), user)) return false;
  }
  return true;
}

#ifndef NETWORKLENS_NO_FILE_IO
bool WriteViewerHtmlFile(const char* path) {
  if (path == nullptr) return false;
  std::FILE* f = std::fopen(path, "wb");
  if (f == nullptr) return false;
  const bool ok = WriteViewerHtml(&FileWrite, f);
  const bool closed = std::fclose(f) == 0;
  return ok && closed;
}
#endif

}  // namespace nl

#else  // !NETWORKLENS_ENABLE : empty stubs, direct calls to nl:: compile and link

namespace nl {

const char* AlertTypeName(AlertType) { return "Disabled"; }

Session::Session(const Config& config) : config_(config) {}

void Session::RecordSent(const char*, u32, const char*) {}
void Session::RecordReceived(const char*, u32, const char*) {}
void Session::UpdatePeer(u32, float, float, float) {}
void Session::RemovePeer(u32) {}
void Session::FrameMark() {}
void Session::Pause() {}
void Session::Resume() {}
bool Session::IsPaused() const { return false; }
void Session::Clear() {}
Config Session::GetConfig() const { return config_; }
u32 Session::CurrentFrame() const { return 0; }
Totals Session::GetTotals() const { return Totals(); }
u32 Session::FrameCount() const { return 0; }
bool Session::GetFrame(u32, FrameStats&) const { return false; }
u32 Session::CopyFrames(FrameStats*, u32) const { return 0; }
u32 Session::EventCount() const { return 0; }
u32 Session::EntityCount() const { return 0; }
u32 Session::CopyEntities(EntityStats*, u32) const { return 0; }
u32 Session::CategoryCount() const { return 0; }
u32 Session::CopyCategories(CategoryStats*, u32) const { return 0; }
u32 Session::CopyPeers(PeerStats*, u32) const { return 0; }
u32 Session::AlertCount() const { return 0; }
u32 Session::CopyAlerts(Alert*, u32) const { return 0; }
u32 Session::GetFrameBreakdown(u32, FrameEntityInfo*, u32) const { return 0; }
bool Session::ExportBinary(WriteFn, void*) const { return false; }
bool Session::ExportJson(WriteFn, void*) const { return false; }
bool Session::ImportBinary(ReadFn, void*) { return false; }
#ifndef NETWORKLENS_NO_FILE_IO
bool Session::ExportBinaryFile(const char*) const { return false; }
bool Session::ExportJsonFile(const char*) const { return false; }
bool Session::ImportBinaryFile(const char*) { return false; }
#endif

bool Init(const Config&) { return false; }
void Shutdown() {}
bool IsInitialized() { return false; }
Session* GetSession() { return nullptr; }
void RecordSent(const char*, u32, const char*) {}
void RecordReceived(const char*, u32, const char*) {}
void UpdatePeer(u32, float, float, float) {}
void RemovePeer(u32) {}
void FrameMark() {}
void Pause() {}
void Resume() {}
bool WriteViewerHtml(WriteFn, void*) { return false; }
#ifndef NETWORKLENS_NO_FILE_IO
bool WriteViewerHtmlFile(const char*) { return false; }
#endif

}  // namespace nl

#endif  // NETWORKLENS_ENABLE

#endif  // NETWORKLENS_IMPLEMENTATION

// ----------------------------------------------------------------------------
//  3. Demo (if NETWORKLENS_DEMO, requires NETWORKLENS_IMPLEMENTATION)
// ----------------------------------------------------------------------------
#ifdef NETWORKLENS_DEMO
// =============================================================================
//  NetworkLens - standalone demo
//
//  Simulates 10 seconds of a 60 fps multiplayer match:
//    - 16 players, 4 vehicles, projectiles, inventories;
//    - an injected BUG: from frame 300 to 420, "Vehicle_01" sends its position
//      every millisecond (instead of 20 times per second);
//    - a client (#7) experiencing a latency spike from frame 150 to 210.
//
//  The program detects anomalies, identifies the culprit, scrubs around
//  the spike sequence, then exports and re-imports the session.
//
//  By default time is SIMULATED (demo runs instantly and reproducibly).
//  --realtime option: real clock, ~10 seconds.
//  Return code: 0 if culprit correctly identified, 1 otherwise.
// =============================================================================

#include <cstdio>
#include <cstdint>
#include <cstring>

#if !NETWORKLENS_ENABLE

int main() {
  std::puts("NetworkLens is disabled (NETWORKLENS_ENABLE=0): nothing to demonstrate.");
  return 0;
}

#else

#include <chrono>
#include <thread>
#include <vector>

namespace {

// ---- simulated clock ---------------------------------------------------------
std::uint64_t g_fakeUs = 0;
std::uint64_t FakeClock() { return g_fakeUs; }

// ---- small pseudo-random generator (reproducible) ------------------------
struct Rng {
  std::uint32_t state = 2463534242u;
  std::uint32_t Next() {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
  }
  std::uint32_t Range(std::uint32_t n) { return Next() % n; }
};

constexpr int kPlayers = 16;
constexpr int kVehicles = 4;
constexpr int kFrames = 600;
constexpr int kBugStart = 300;
constexpr int kBugEnd = 420;
constexpr int kLagPeer = 7;
constexpr int kLagStart = 150;
constexpr int kLagEnd = 210;
constexpr std::uint64_t kFrameUs = 16667;  // ~60 fps

// Alert callback: called directly, internal lock held -> do not call any NetworkLens function.
void OnAlert(const nl::Alert& a, void*) {
  std::printf("  [Live ALERT] frame %u: %s\n", static_cast<unsigned>(a.frame), a.message);
}

}  // namespace

int main(int argc, char** argv) {
  const bool realtime = argc > 1 && std::strcmp(argv[1], "--realtime") == 0;

  // ---- 1. Integration: a few lines -----------------------------------------
  nl::Config cfg;
  cfg.anomaly.maxSendsPerSecond = 120;
  cfg.anomaly.rateWindowUs = 1000000;
  cfg.onAlert = &OnAlert;
  if (!realtime) cfg.clock = &FakeClock;
  NL_Init(cfg);

  std::printf("NetworkLens demo - %d players, %d vehicles, %d frames (%s)\n", kPlayers, kVehicles,
              kFrames, realtime ? "realtime" : "simulated time");
  std::printf("Injected bug: Vehicle_01 spams its position from frame %d to %d.\n\n", kBugStart,
              kBugEnd);

  // ---- 2. Game loop simulation -------------------------------------------
  Rng rng;
  char name[48];
  for (int frame = 0; frame < kFrames; ++frame) {
    const std::uint64_t t0 = g_fakeUs;

    for (int p = 0; p < kPlayers; ++p) {
      std::snprintf(name, sizeof(name), "Player_%02d", p);
      NL_RecordReceived(name, 16);                          // player inputs
      if ((frame + p) % 2 == 0) NL_RecordSent(name, 40);    // position, 30 Hz
      if ((frame + p * 5) % 90 == 0) {
        std::snprintf(name, sizeof(name), "Inventory_%02d", p);
        NL_RecordSent(name, 200);                           // inventory, occasional
      }
    }
    for (int v = 0; v < kVehicles; ++v) {
      if ((frame + v) % 3 == 0) {
        std::snprintf(name, sizeof(name), "Vehicle_%02d", v + 1);
        NL_RecordSent(name, 64);                            // position, 20 Hz
      }
    }
    if (rng.Range(4) == 0) {
      std::snprintf(name, sizeof(name), "Projectile_%02u", static_cast<unsigned>(rng.Range(8)));
      NL_RecordSent(name, 24);                              // shot
    }

    // The bug: Vehicle_01 sends its position every millisecond.
    if (frame >= kBugStart && frame < kBugEnd) {
      for (int k = 0; k < 16; ++k) {
        if (!realtime) g_fakeUs = t0 + static_cast<std::uint64_t>(k) * 1000u;
        NL_RecordSent("Vehicle_01", 128);
      }
    }

    // Client state (ping / jitter / loss).
    for (int p = 0; p < kPlayers; ++p) {
      float ping = 30.0f + static_cast<float>(rng.Range(20));
      if (p == kLagPeer && frame >= kLagStart && frame < kLagEnd) ping = 400.0f;
      NL_UpdatePeer(static_cast<std::uint32_t>(p), ping, static_cast<float>(rng.Range(8)),
                    static_cast<float>(rng.Range(3)) * 0.5f);
    }

    if (realtime) {
      std::this_thread::sleep_for(std::chrono::milliseconds(16));
    } else {
      g_fakeUs = t0 + kFrameUs;
    }
    NL_FrameMark();
  }

  // ---- 3. Analysis (the "VCR") ---------------------------------------------------
  NL_Pause();  // nothing is recorded anymore; we can browse history
  nl::Session* s = nl::GetSession();
  if (s == nullptr) return 1;

  std::vector<nl::FrameStats> frames(s->FrameCount());
  const std::uint32_t nFrames = s->CopyFrames(frames.data(), static_cast<std::uint32_t>(frames.size()));
  if (nFrames == 0) return 1;

  // Traffic peak.
  std::uint32_t peak = 0;
  for (std::uint32_t i = 1; i < nFrames; ++i) {
    const std::uint64_t a = static_cast<std::uint64_t>(frames[i].bytesSent) + frames[i].bytesReceived;
    const std::uint64_t b = static_cast<std::uint64_t>(frames[peak].bytesSent) + frames[peak].bytesReceived;
    if (a > b) peak = i;
  }

  // ASCII graph: 60 columns (max per frame group), '^' = alert in group.
  std::printf("\nBandwidth per frame (sent + received), 1 column = %u frames:\n",
              static_cast<unsigned>(nFrames / 60));
  const char* ramp = " .:-=+*#%@";
  const std::uint32_t perCol = nFrames / 60 > 0 ? nFrames / 60 : 1;
  std::uint64_t globalMax = 1;
  for (std::uint32_t i = 0; i < nFrames; ++i) {
    const std::uint64_t t = static_cast<std::uint64_t>(frames[i].bytesSent) + frames[i].bytesReceived;
    if (t > globalMax) globalMax = t;
  }
  char graph[64] = {};
  char marks[64] = {};
  for (std::uint32_t col = 0; col < 60; ++col) {
    std::uint64_t m = 0;
    for (std::uint32_t k = 0; k < perCol; ++k) {
      const std::uint32_t i = col * perCol + k;
      if (i >= nFrames) break;
      const std::uint64_t t = static_cast<std::uint64_t>(frames[i].bytesSent) + frames[i].bytesReceived;
      if (t > m) m = t;
    }
    graph[col] = ramp[(m * 9) / globalMax];
    marks[col] = ' ';
  }
  std::vector<nl::Alert> alerts(s->AlertCount());
  const std::uint32_t nAlerts = s->CopyAlerts(alerts.data(), static_cast<std::uint32_t>(alerts.size()));
  for (std::uint32_t a = 0; a < nAlerts; ++a) {
    const std::uint32_t idx = alerts[a].frame >= frames[0].frame ? alerts[a].frame - frames[0].frame : 0;
    const std::uint32_t col = idx / perCol;
    if (col < 60) marks[col] = '^';
  }
  std::printf("  |%s|\n  |%s|  (^ = alert)\n", graph, marks);

  // Anomalies log.
  std::printf("\nDetected anomalies (%u):\n", static_cast<unsigned>(nAlerts));
  for (std::uint32_t a = 0; a < nAlerts; ++a) {
    std::printf("  frame %3u | %6.2f s | %-14s | %s\n", static_cast<unsigned>(alerts[a].frame),
                static_cast<double>(alerts[a].timestampUs) / 1e6, nl::AlertTypeName(alerts[a].type),
                alerts[a].message);
  }

  // Peak frame details.
  const nl::FrameStats& pf = frames[peak];
  std::printf("\nTraffic peak: frame %u (%u bytes sent + %u received)\n",
              static_cast<unsigned>(pf.frame), static_cast<unsigned>(pf.bytesSent),
              static_cast<unsigned>(pf.bytesReceived));
  nl::FrameEntityInfo top[5];
  const std::uint32_t nTop = s->GetFrameBreakdown(pf.frame, top, 5);
  for (std::uint32_t i = 0; i < nTop; ++i) {
    std::printf("  %-14s sent %5u B (%2u msgs)   received %4u B\n", top[i].name,
                static_cast<unsigned>(top[i].sentBytes), static_cast<unsigned>(top[i].sentCalls),
                static_cast<unsigned>(top[i].recvBytes));
  }
  const bool culpritFound = nTop > 0 && std::strcmp(top[0].name, "Vehicle_01") == 0;
  std::printf("%s\n", culpritFound ? "=> Culprit identified: Vehicle_01"
                                    : "=> FAILURE: culprit not identified");

  // Replay: frame-by-frame navigation around the peak.
  std::printf("\nReplay around peak:\n");
  for (int d = -2; d <= 2; ++d) {
    const long long i = static_cast<long long>(peak) + d;
    if (i < 0 || i >= static_cast<long long>(nFrames)) continue;
    const nl::FrameStats& f = frames[static_cast<std::size_t>(i)];
    std::printf("  %s frame %3u : %5u bytes, %2u messages sent\n", d == 0 ? ">" : " ",
                static_cast<unsigned>(f.frame),
                static_cast<unsigned>(f.bytesSent + f.bytesReceived),
                static_cast<unsigned>(f.callsSent));
  }

  // Top consumers across the entire session.
  std::vector<nl::EntityStats> ents(s->EntityCount());
  const std::uint32_t nEnt = s->CopyEntities(ents.data(), static_cast<std::uint32_t>(ents.size()));
  std::printf("\nTop 3 entities (bytes sent across session):\n");
  for (int rank = 0; rank < 3; ++rank) {
    std::uint32_t best = 0;
    std::uint64_t bestBytes = 0;
    for (std::uint32_t i = 0; i < nEnt; ++i) {
      if (ents[i].sentBytes > bestBytes) {
        bestBytes = ents[i].sentBytes;
        best = i;
      }
    }
    if (bestBytes == 0) break;
    std::printf("  %-14s %8llu bytes (%llu msgs)\n", ents[best].name,
                static_cast<unsigned long long>(ents[best].sentBytes),
                static_cast<unsigned long long>(ents[best].sentCalls));
    ents[best].sentBytes = 0;  // local copy: exclude from next ranking
  }

  // ---- 4. Session export and re-import ----------------------------------------------
  bool reloadOk = true;
#ifndef NETWORKLENS_NO_FILE_IO
  const bool savedBin = s->ExportBinaryFile("networklens_demo.nls");
  const bool savedJson = s->ExportJsonFile("networklens_demo.json");
  nl::WriteViewerHtmlFile("networklens_viewer.html");
  std::printf("\nExport: networklens_demo.nls (%s), networklens_demo.json (%s)\n",
              savedBin ? "ok" : "FAILURE", savedJson ? "ok" : "FAILURE");

  nl::Session loaded;
  reloadOk = savedBin && loaded.ImportBinaryFile("networklens_demo.nls") &&
             loaded.FrameCount() == s->FrameCount() && loaded.EntityCount() == s->EntityCount() &&
             loaded.AlertCount() == s->AlertCount() && loaded.EventCount() == s->EventCount();
  if (reloadOk) {
    nl::FrameEntityInfo again[1];
    reloadOk = loaded.GetFrameBreakdown(pf.frame, again, 1) == 1 &&
               std::strcmp(again[0].name, "Vehicle_01") == 0;
  }
  std::printf("Re-import: %s (%u frames, %u entities, %u alerts)\n", reloadOk ? "OK" : "FAILURE",
              static_cast<unsigned>(loaded.FrameCount()), static_cast<unsigned>(loaded.EntityCount()),
              static_cast<unsigned>(loaded.AlertCount()));
#endif

  NL_Shutdown();
  return (culpritFound && reloadOk) ? 0 : 1;
}

#endif  // NETWORKLENS_ENABLE

#endif  // NETWORKLENS_DEMO

#endif  // NETWORKLENS_HPP