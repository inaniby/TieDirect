// Capability table parsing (capabilities.def -> CapabilityEntry rows).
#include "manifest/capabilities.h"

#include "manifest/diag_util.h"

#if __has_include("capabilities_data.h")
#include "capabilities_data.h"  // generated: kCapabilitiesDefText
#else
// Direct g++ builds without the CMake generation step fall back to
// reading the .def next to this file is NOT possible (no runtime path);
// instead the test harness generates capabilities_data.h (see
// tests/*/run_tests.py). This branch only exists to give a clear error.
static const char kCapabilitiesDefText[] = "";
#endif

namespace tiedirect {

namespace {
std::string Trim(const std::string& s) {
  size_t b = s.find_first_not_of(" \t\r");
  if (b == std::string::npos) return "";
  size_t e = s.find_last_not_of(" \t\r");
  return s.substr(b, e - b + 1);
}

std::vector<std::string> SplitComma(const std::string& s) {
  std::vector<std::string> out;
  size_t p = 0;
  while (p < s.size()) {
    size_t comma = s.find(',', p);
    out.push_back(Trim(s.substr(
        p, comma == std::string::npos ? std::string::npos : comma - p)));
    if (comma == std::string::npos) break;
    p = comma + 1;
  }
  return out;
}
}  // namespace

bool parse_capabilities_text(const std::string& text,
                             std::vector<CapabilityEntry>* out,
                             Diagnostics& diags) {
  out->clear();
  size_t pos = 0;
  size_t line_no = 0;
  while (pos <= text.size()) {
    size_t eol = text.find('\n', pos);
    std::string raw = (eol == std::string::npos)
                          ? text.substr(pos)
                          : text.substr(pos, eol - pos);
    pos = (eol == std::string::npos) ? text.size() + 1 : eol + 1;
    ++line_no;
    std::string line = Trim(raw);
    if (line.empty() || line[0] == '#') continue;
    size_t eq = line.find('=');
    if (eq == std::string::npos) {
      manifest_detail::ReportError(diags, "CLI-000",
                                   "capabilities.def 行缺少 '='（行 " +
                                       std::to_string(line_no) + "）: " +
                                       line);
      return false;
    }
    CapabilityEntry entry;
    entry.name = Trim(line.substr(0, eq));
    if (entry.name.empty()) {
      manifest_detail::ReportError(diags, "CLI-000",
                                   "capabilities.def 能力名为空（行 " +
                                       std::to_string(line_no) + ")");
      return false;
    }
    std::string rhs = Trim(line.substr(eq + 1));
    // Split off an optional "; queries ..." tail. A bare `queries ...`
    // right-hand side (no permissions at all, e.g. the tts row) is
    // also accepted — the .def header documents it as the example form.
    std::string perm_part = rhs;
    std::string query_part;
    if (rhs.rfind("queries", 0) == 0 &&
        (rhs.size() == 7 || rhs[7] == ' ' || rhs[7] == '\t')) {
      perm_part.clear();
      query_part = Trim(rhs.substr(7));
    }
    size_t semi = rhs.find(';');
    if (semi != std::string::npos) {
      perm_part = Trim(rhs.substr(0, semi));
      query_part = Trim(rhs.substr(semi + 1));
      if (query_part.rfind("queries", 0) != 0) {
        manifest_detail::ReportError(diags, "CLI-000",
                                     "capabilities.def ';' 后须为 queries（行 " +
                                         std::to_string(line_no) + ")");
        return false;
      }
      query_part = Trim(query_part.substr(7));
    }
    if (!perm_part.empty()) {
      for (const auto& item : SplitComma(perm_part)) {
        if (item.empty()) continue;
        entry.permissions.push_back(item);
      }
    }
    if (!query_part.empty()) {
      for (const auto& item : SplitComma(query_part)) {
        if (item.rfind("intent:", 0) == 0) {
          QueryDecl q;
          q.kind = "intent";
          q.action = item.substr(7);
          entry.queries.push_back(q);
        } else if (item.rfind("package:", 0) == 0) {
          QueryDecl q;
          q.kind = "package";
          q.name = item.substr(8);
          entry.queries.push_back(q);
        } else if (item.rfind("provider:", 0) == 0) {
          QueryDecl q;
          q.kind = "provider";
          q.name = item.substr(9);
          entry.queries.push_back(q);
        } else {
          manifest_detail::ReportError(diags, "CLI-000",
                                       "capabilities.def queries 项非法（行 " +
                                           std::to_string(line_no) +
                                           "）: " + item);
          return false;
        }
      }
    }
    out->push_back(std::move(entry));
  }
  return true;
}

bool load_capabilities(std::vector<CapabilityEntry>* out,
                       Diagnostics& diags) {
  if (kCapabilitiesDefText[0] == '\0') {
    manifest_detail::ReportError(
        diags, "CLI-000",
        "capabilities.def 未嵌入（构建时须由 CMake 生成 capabilities_data.h）");
    return false;
  }
  return parse_capabilities_text(kCapabilitiesDefText, out, diags);
}

const CapabilityEntry* find_capability(
    const std::vector<CapabilityEntry>& table, const std::string& name) {
  for (const auto& e : table)
    if (e.name == name) return &e;
  // D-INT-72: 中文能力名 → capabilities.def 英文键。源码是中文，
  // @附加能力 写中文名（"语音合成"），而 .def 用英文键（"tts"）；
  // validate() 侧的 capability_permissions 也用中文键，故此处以
  // 中文名为准做别名映射。无别名的中文名（如"定位"/"相机"/
  // "传感器"，.def 里无对应行）返回空，由调用方报 CLI-301。
  const std::string& key = capability_def_key(name);
  if (key != name)
    for (const auto& e : table)
      if (e.name == key) return &e;
  return nullptr;
}

// D-INT-72: 中文能力名 → capabilities.def 英文键。只含 .def 里有
// 行的能力；其余中文名原样返回（find_capability 查不到即 CLI-301）。
std::string capability_def_key(const std::string& name) {
  if (name == "通知") return "notify";
  if (name == "Wifi" || name == "无线网络") return "wifi-scan";
  if (name == "语音合成") return "tts";
  return name;
}

std::vector<std::string> known_capability_names(
    const std::vector<CapabilityEntry>& table) {
  std::vector<std::string> out;
  for (const auto& e : table) out.push_back(e.name);
  return out;
}

}  // namespace tiedirect
