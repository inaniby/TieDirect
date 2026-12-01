// R.txt reading (design §5.7): every line must fully match the
// Chromium regex `^(int(?:\[\])?) (\w+) (\w+) (.+)$`; any non-matching
// line is BND-151. IDs are placeholders in stage 1 (`provisional=true`);
// final renumbering is a stage-3 resource-pipeline job.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "common/diagnostics.h"

namespace tiedirect {

struct ResourceEntry {
  std::string kind;  // "int" or "int[]"
  std::string type;  // e.g. "string", "layout"
  std::string name;  // e.g. "app_name"
  std::vector<uint32_t> values;  // int: 1 value; int[]: N values
  std::string source_aar;        // source AAR path
};

struct RTable {
  std::vector<ResourceEntry> entries;
  std::string source_aar;

  // Parse R.txt bytes (UTF-8, optional BOM, \n or \r\n). False + BND-151
  // (bad line) / BND-152 (bad value) on failure.
  static bool LoadFromBytes(const std::vector<uint8_t>& bytes,
                            const std::string& source_aar, RTable* out,
                            Diagnostics& diags);
  static bool LoadFromFile(const std::string& path, RTable* out,
                           Diagnostics& diags);

  const ResourceEntry* Find(const std::string& type,
                            const std::string& name) const;
};

// Merged view across AARs (§5.7): one winner per (type, name), losers
// recorded, provisional IDs kept as-is in stage 1.
struct ResourceTableEntry {
  std::string type;
  std::string name;
  ResourceEntry winner;
  std::vector<ResourceEntry> losers;
  bool provisional = true;  // stage 1: always true
};

class ResourceTable {
 public:
  // Merge in order: app entries first (they always win), then dependency
  // tables in declaration order (earlier wins).
  void AddAppEntries(const RTable& table);
  void AddDependencyTable(const RTable& table);
  const ResourceTableEntry* Find(const std::string& type,
                                 const std::string& name) const;
  const std::vector<ResourceTableEntry>& entries() const { return entries_; }

 private:
  std::vector<ResourceTableEntry> entries_;
};

}  // namespace tiedirect
