// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// PlaydenMulti: global download bandwidth cap. One queue job runs at a time, so one
// shared token bucket is effectively per-job; its parallel workers share the bucket.
// Charged BETWEEN requests (after a response lands, before returning it), never inside
// a transfer: chunk timeouts stay untouched and the journal sees the chunk first.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <thread>

namespace playden::stores {

inline std::atomic<std::uint64_t>& DownloadCapBytesPerSecond() {
  static std::atomic<std::uint64_t> cap{0};  // 0 = unlimited
  return cap;
}
inline void SetDownloadCapMBps(std::uint64_t mbps) {
  DownloadCapBytesPerSecond().store(mbps * 1000 * 1000);
}

// Sleep until `bytes` fits the cap. Cancel-aware in <=100ms slices.
inline void ChargeDownloadBytes(std::uint64_t bytes, const std::atomic<bool>& cancel) {
  const std::uint64_t cap = DownloadCapBytesPerSecond().load();
  if (cap == 0 || bytes == 0) return;
  static std::mutex mutex;
  static std::chrono::steady_clock::time_point next{};
  std::chrono::steady_clock::time_point wait_until;
  {
    std::lock_guard<std::mutex> lock(mutex);
    const auto now = std::chrono::steady_clock::now();
    const auto start = next > now ? next : now;
    const auto cost = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::duration<double>(static_cast<double>(bytes) / static_cast<double>(cap)));
    wait_until = start + cost;
    next = wait_until;
  }
  while (!cancel.load()) {
    const auto now = std::chrono::steady_clock::now();
    if (now >= wait_until) break;
    const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(wait_until - now);
    std::this_thread::sleep_for(std::min<std::chrono::milliseconds>(remaining, std::chrono::milliseconds(100)));
  }
}

}  // namespace playden::stores
