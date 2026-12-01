#include "common/diagnostics.h"

namespace tiedirect {

const Diagnostic Diagnostics::kNoError = Diagnostic();

void Diagnostics::set_file_path(uint32_t file_id, std::string path) {
  for (auto& entry : file_paths_) {
    if (entry.first == file_id) {
      entry.second = std::move(path);
      return;
    }
  }
  file_paths_.push_back(std::make_pair(file_id, std::move(path)));
}

std::string Diagnostics::file_path_for(uint32_t file_id) const {
  for (const auto& entry : file_paths_) {
    if (entry.first == file_id) return entry.second;
  }
  return std::string();
}

void Diagnostics::report(Diagnostic d) {
  if (d.file_path.empty()) d.file_path = file_path_for(d.range.begin.file);
  items_.push_back(std::move(d));
}

void Diagnostics::report(Diagnostic::Level level, std::string code, std::string message,
                         SourceRange range, std::string hint) {
  Diagnostic d;
  d.level = level;
  d.code = std::move(code);
  d.message = std::move(message);
  d.range = range;
  d.hint = std::move(hint);
  report(std::move(d));
}

bool Diagnostics::has_errors() const {
  for (const auto& item : items_) {
    if (item.level == Diagnostic::Level::Error) return true;
  }
  return false;
}

size_t Diagnostics::error_count() const {
  size_t count = 0;
  for (const auto& item : items_) {
    if (item.level == Diagnostic::Level::Error) ++count;
  }
  return count;
}

const Diagnostic& Diagnostics::first_error() const {
  for (const auto& item : items_) {
    if (item.level == Diagnostic::Level::Error) return item;
  }
  return kNoError;
}

void Diagnostics::truncate_to(size_t n) {
  if (n < items_.size()) items_.resize(n);
}

namespace {

void append_json_string(std::string& out, const std::string& value) {
  static const char kHex[] = "0123456789abcdef";
  out.push_back('"');
  for (unsigned char c : value) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      default:
        if (c < 0x20) {
          out += "\\u00";
          out.push_back(kHex[(c >> 4) & 0xF]);
          out.push_back(kHex[c & 0xF]);
        } else {
          out.push_back(static_cast<char>(c));
        }
        break;
    }
  }
  out.push_back('"');
}

}  // namespace

std::string Diagnostics::to_json() const {
  std::string out = "[";
  bool first = true;
  for (const auto& item : items_) {
    if (!first) out.push_back(',');
    first = false;
    out += "{\"level\":";
    append_json_string(out, item.level == Diagnostic::Level::Error ? "error" : "warning");
    out += ",\"code\":";
    append_json_string(out, item.code);
    out += ",\"message\":";
    append_json_string(out, item.message);
    out += ",\"file\":";
    append_json_string(out, item.file_path);
    out += ",\"line\":";
    out += std::to_string(item.range.begin.line);
    out += ",\"column\":";
    out += std::to_string(item.range.begin.column);
    out += ",\"hint\":";
    append_json_string(out, item.hint);
    out.push_back('}');
  }
  out.push_back(']');
  return out;
}

}  // namespace tiedirect
