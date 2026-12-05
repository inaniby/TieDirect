// Capability table (design §6.1): capability name -> declaration list.
// The table lives in capabilities.def (data file); this module only
// parses it. The .def text is embedded at build time by CMake
// (capabilities_data.h, generated from capabilities.def) so the
// compiler binary carries no runtime file dependency.
#pragma once

#include <string>
#include <vector>

#include "common/diagnostics.h"
#include "manifest/manifest_decl.h"

namespace tiedirect {

struct CapabilityEntry {
  std::string name;
  std::vector<std::string> permissions;
  std::vector<QueryDecl> queries;
  std::vector<ManifestComponent> components;  // stage 1: always empty
};

// Parse the embedded capabilities.def. False + diagnostic on malformed
// rows (this is a compiler bug, not user input: code CLI-000).
bool load_capabilities(std::vector<CapabilityEntry>* out, Diagnostics& diags);

// Parse capabilities.def text (exposed for tests).
bool parse_capabilities_text(const std::string& text,
                             std::vector<CapabilityEntry>* out,
                             Diagnostics& diags);

const CapabilityEntry* find_capability(
    const std::vector<CapabilityEntry>& table, const std::string& name);
std::vector<std::string> known_capability_names(
    const std::vector<CapabilityEntry>& table);

// D-INT-72: 中文能力名 -> capabilities.def 英文键（"语音合成"->"tts"
// 等）。无别名的名字原样返回。
std::string capability_def_key(const std::string& name);

}  // namespace tiedirect
