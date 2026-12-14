#include "CoreCount.h"

#include <thread>
#include <vector>

#ifdef _WIN32
// THORNSWOOD (Thornswood #7444): without WIN32_LEAN_AND_MEAN, Windows.h
// declares Winsock 1, which cannot share a file with the Winsock 2 that
// SLikeNet includes, and without NOMINMAX it defines min and max.
// server_guest_lib compiles in batches (Thornswood #7247), so this file shares
// one with the Papyrus classes, which reach SLikeNet.
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <Windows.h>
#elif defined(__linux__)
#include <fstream>
#include <string>
#include <unordered_set>
#endif

namespace MpParallel {

size_t PhysicalCoreCount()
{
  size_t fallback = std::thread::hardware_concurrency();
  
#ifdef _WIN32
  DWORD length = 0;
  GetLogicalProcessorInformation(nullptr, &length);
  if (length == 0 && GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
    return fallback > 1 ? fallback / 2 : 1;
  }

  std::vector<SYSTEM_LOGICAL_PROCESSOR_INFORMATION> buffer(
    length / sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION));
  if (!GetLogicalProcessorInformation(buffer.data(), &length)) {
    return fallback > 1 ? fallback / 2 : 1;
  }

  size_t physicalCores = 0;
  for (const auto& info : buffer) {
    if (info.Relationship == RelationProcessorCore) {
      physicalCores++;
    }
  }
  return physicalCores > 0 ? physicalCores : (fallback > 1 ? fallback / 2 : 1);
#elif defined(__linux__)
  // Count distinct (physical id, core id) pairs in /proc/cpuinfo. Present on
  // x86, so SMT siblings collapse to one core each.
  std::ifstream cpuinfo("/proc/cpuinfo");
  if (!cpuinfo.is_open()) {
    return fallback > 1 ? fallback / 2 : 1;
  }
  std::unordered_set<std::string> cores;
  std::string line;
  std::string currentPhysicalId;
  std::string currentCoreId;
  size_t processorEntries = 0;

  const auto flush = [&] {
    if (!currentPhysicalId.empty() && !currentCoreId.empty()) {
      cores.insert(currentPhysicalId + "-" + currentCoreId);
    }
    currentPhysicalId.clear();
    currentCoreId.clear();
  };

  while (std::getline(cpuinfo, line)) {
    if (line.find("processor") == 0) {
      ++processorEntries;
    } else if (line.find("physical id") == 0) {
      const size_t pos = line.find(':');
      if (pos != std::string::npos) {
        currentPhysicalId = line.substr(pos + 1);
      }
    } else if (line.find("core id") == 0) {
      const size_t pos = line.find(':');
      if (pos != std::string::npos) {
        currentCoreId = line.substr(pos + 1);
      }
    } else if (line.empty()) {
      flush();
    }
  }
  // The last block is not followed by a blank line on every kernel.
  flush();

  if (!cores.empty()) {
    return cores.size();
  }

  // No topology fields. This is the normal shape of /proc/cpuinfo on aarch64
  // -- a Graviton instance lists `processor` entries and no `core id` at all
  // -- and those parts have no SMT, so every processor entry *is* a physical
  // core. Halving here, as the previous revision did, would have given a
  // 16-core Graviton 8 workers. Falling back to the processor count is right
  // wherever the topology fields are absent because there is no topology to
  // report; the halving fallback is kept only for the case where the file
  // could not be read at all and SMT cannot be ruled out.
  if (processorEntries > 0) {
    return processorEntries;
  }
  return fallback > 1 ? fallback / 2 : 1;
#else
  return fallback > 1 ? fallback / 2 : 1;
#endif
}

}
