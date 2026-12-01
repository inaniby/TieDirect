// R.txt reader (design §5.7, Chromium regex, whole-line match).
#include "binding/diag_util.h"
#include "binding/r_table.h"

#include <regex>

namespace tiedirect {

namespace {
// R.txt integer values are usually `0x...` hex, but real AARs also use
// plain decimal (styleable attribute indices: `int styleable
// ActionBar_background 0`). Both forms are accepted; anything else is
// BND-152. (Found by the binding tests against the real appcompat AAR:
// 434 of its 1682 lines are decimal.)
bool ParseIntValue(const std::string& text, uint32_t* out) {
  if (text.empty()) return false;
  uint64_t v = 0;
  if (text.size() >= 3 && text[0] == '0' &&
      (text[1] == 'x' || text[1] == 'X')) {
    for (size_t i = 2; i < text.size(); ++i) {
      char c = text[i];
      uint32_t d;
      if (c >= '0' && c <= '9') d = static_cast<uint32_t>(c - '0');
      else if (c >= 'a' && c <= 'f') d = static_cast<uint32_t>(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F')
        d = static_cast<uint32_t>(c - 'A' + 10);
      else return false;
      v = (v << 4) | d;
      if (v > 0xFFFFFFFFull) return false;
    }
  } else {
    for (char c : text) {
      if (c < '0' || c > '9') return false;
      v = v * 10 + static_cast<uint32_t>(c - '0');
      if (v > 0xFFFFFFFFull) return false;
    }
  }
  *out = static_cast<uint32_t>(v);
  return true;
}

std::string Trim(const std::string& s) {
  size_t b = s.find_first_not_of(" \t");
  if (b == std::string::npos) return "";
  size_t e = s.find_last_not_of(" \t");
  return s.substr(b, e - b + 1);
}
}  // namespace

bool RTable::LoadFromBytes(const std::vector<uint8_t>& bytes,
                           const std::string& source_aar, RTable* out,
                           Diagnostics& diags) {
  out->entries.clear();
  out->source_aar = source_aar;
  std::string text(bytes.begin(), bytes.end());
  size_t pos = 0;
  // Skip UTF-8 BOM.
  if (text.size() >= 3 && static_cast<uint8_t>(text[0]) == 0xEF &&
      static_cast<uint8_t>(text[1]) == 0xBB &&
      static_cast<uint8_t>(text[2]) == 0xBF)
    pos = 3;
  static const std::regex kLineRe(
      R"(^(int(?:\[\])?) (\w+) (\w+) (.+)$)", std::regex::ECMAScript);
  size_t line_no = 0;
  while (pos < text.size()) {
    size_t eol = text.find('\n', pos);
    std::string line = (eol == std::string::npos)
                           ? text.substr(pos)
                           : text.substr(pos, eol - pos);
    pos = (eol == std::string::npos) ? text.size() : eol + 1;
    ++line_no;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (Trim(line).empty()) continue;  // blank lines tolerated
    std::smatch m;
    if (!std::regex_match(line, m, kLineRe)) {
      binding_detail::ReportError(diags, "BND-151",
                  "R.txt 行格式不符（行 " + std::to_string(line_no) + "）: " +
                      line,
                  source_aar);
      return false;
    }
    ResourceEntry e;
    e.kind = m[1].str();
    e.type = m[2].str();
    e.name = m[3].str();
    e.source_aar = source_aar;
    std::string value_text = Trim(m[4].str());
    if (e.kind == "int") {
      uint32_t v = 0;
      if (!ParseIntValue(value_text, &v)) {
        binding_detail::ReportError(diags, "BND-152",
                    "R.txt int 值格式不符（行 " + std::to_string(line_no) +
                        "）: " + value_text,
                    source_aar);
        return false;
      }
      e.values.push_back(v);
    } else {  // int[]
      if (value_text.size() < 2 || value_text.front() != '{' ||
          value_text.back() != '}') {
        binding_detail::ReportError(diags, "BND-152",
                    "R.txt int[] 值格式不符（行 " + std::to_string(line_no) +
                        "）: " + value_text,
                    source_aar);
        return false;
      }
      std::string inner = value_text.substr(1, value_text.size() - 2);
      if (!Trim(inner).empty()) {
        size_t p = 0;
        while (p < inner.size()) {
          size_t comma = inner.find(',', p);
          std::string item =
              Trim(inner.substr(p, comma == std::string::npos
                                       ? std::string::npos
                                       : comma - p));
          uint32_t v = 0;
          if (!ParseIntValue(item, &v)) {
            binding_detail::ReportError(diags, "BND-152",
                        "R.txt int[] 元素格式不符（行 " +
                            std::to_string(line_no) + "）: " + item,
                        source_aar);
            return false;
          }
          e.values.push_back(v);
          if (comma == std::string::npos) break;
          p = comma + 1;
        }
      }
    }
    out->entries.push_back(std::move(e));
  }
  return true;
}

bool RTable::LoadFromFile(const std::string& path, RTable* out,
                          Diagnostics& diags) {
  std::vector<uint8_t> bytes;
  FILE* f = fopen(path.c_str(), "rb");
  if (f == nullptr) {
    binding_detail::ReportError(diags, "BND-142", "R.txt 文件不存在或不可读: " + path, path);
    return false;
  }
  uint8_t buf[65536];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
    bytes.insert(bytes.end(), buf, buf + n);
  fclose(f);
  return LoadFromBytes(bytes, path, out, diags);
}

const ResourceEntry* RTable::Find(const std::string& type,
                                  const std::string& name) const {
  for (const auto& e : entries)
    if (e.type == type && e.name == name) return &e;
  return nullptr;
}

void ResourceTable::AddAppEntries(const RTable& table) {
  for (const auto& e : table.entries) {
    ResourceTableEntry* slot = nullptr;
    for (auto& s : entries_)
      if (s.type == e.type && s.name == e.name) slot = &s;
    if (slot == nullptr) {
      ResourceTableEntry ne;
      ne.type = e.type;
      ne.name = e.name;
      ne.winner = e;
      ne.provisional = true;
      entries_.push_back(std::move(ne));
    } else {
      slot->losers.push_back(slot->winner);
      slot->winner = e;  // app always wins
    }
  }
}

void ResourceTable::AddDependencyTable(const RTable& table) {
  for (const auto& e : table.entries) {
    ResourceTableEntry* slot = nullptr;
    for (auto& s : entries_)
      if (s.type == e.type && s.name == e.name) slot = &s;
    if (slot == nullptr) {
      ResourceTableEntry ne;
      ne.type = e.type;
      ne.name = e.name;
      ne.winner = e;
      ne.provisional = true;
      entries_.push_back(std::move(ne));
    } else {
      slot->losers.push_back(e);  // earlier dependency wins
    }
  }
}

const ResourceTableEntry* ResourceTable::Find(const std::string& type,
                                              const std::string& name) const {
  for (const auto& e : entries_)
    if (e.type == type && e.name == name) return &e;
  return nullptr;
}

}  // namespace tiedirect
