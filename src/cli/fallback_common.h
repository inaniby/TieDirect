// fallback_common.h — 临时后备：src/common 尚未落盘时的 Diagnostics / Arena。
//
// 本文件只在 src/common/diagnostics.h 与 src/common/arena.h 均不存在时
// 被 driver.h 引入；src/common 落盘后本文件即废止（应删除）。
// 此处的 API 逐字按 STAGE1-DESIGN.md §1.2.1 的冻结签名写：
//   Diagnostic{level, code, message, range, file_path}
//   Diagnostics::report / has_errors / first_error / to_json
//   Arena::make<T> / reset
//   SourceLoc / SourceRange（列按码点计，1-based）
// 另补一个 to_json 需要的 errors() 访问器与一个可选 hint 字段；hint 不
// 影响冻结签名（Diagnostic 是聚合初始化结构，多一个默认字段无害）。
// 诊断 JSON 形态按设计 §7.5 / D 组 N21：
//   {"first_error": {...}, "errors": [...], "error_count": N}
// 每条错误含 file/line/column/code/message 五字段（hint 有则附带）。
#pragma once

#include <cstdio>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace tiedirect {

struct SourceLoc {
  uint32_t file = 0;
  uint32_t line = 1;
  uint32_t column = 1;
};

struct SourceRange {
  SourceLoc begin;
  SourceLoc end;
};

struct Diagnostic {
  enum class Level { Error, Warning };
  Level level = Level::Error;
  std::string code;
  std::string message;
  SourceRange range;
  std::string file_path;
  std::string hint;  // 可空；--verbose 时打印 "  提示：<hint>"
};

class Diagnostics {
 public:
  void report(Diagnostic d) { items_.push_back(std::move(d)); }

  bool has_errors() const {
    for (const auto& d : items_) {
      if (d.level == Diagnostic::Level::Error) return true;
    }
    return false;
  }

  const Diagnostic& first_error() const {
    for (const auto& d : items_) {
      if (d.level == Diagnostic::Level::Error) return d;
    }
    return items_.front();  // 调用方须先查 has_errors()；此处只防空解引用
  }

  const std::vector<Diagnostic>& items() const { return items_; }

  std::vector<Diagnostic> errors() const {
    std::vector<Diagnostic> out;
    for (const auto& d : items_) {
      if (d.level == Diagnostic::Level::Error) out.push_back(d);
    }
    return out;
  }

  size_t error_count() const { return errors().size(); }

  // 全部错误清单 JSON（diagnose --format json 与 complete 共用形态）。
  // 形态：{"first_error": {...}, "errors": [...], "error_count": N}，
  // 每条错误含 file/line/column/code/message 五字段（hint 有则附带）。
  std::string to_json() const {
    std::string out = "{\"first_error\": ";
    const auto errs = errors();
    if (errs.empty()) {
      out += "null";
    } else {
      out += diagnostic_to_json(errs.front());
    }
    out += ", \"errors\": [";
    bool first = true;
    for (const auto& d : errs) {
      if (!first) out += ", ";
      first = false;
      out += diagnostic_to_json(d);
    }
    out += "], \"error_count\": " + std::to_string(errs.size()) + "}";
    return out;
  }

 private:
  static std::string json_escape(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
      switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
          if (c < 0x20) {
            char buf[8];
            std::snprintf(buf, sizeof(buf), "\\u%04x", c);
            out += buf;
          } else {
            out += static_cast<char>(c);
          }
      }
    }
    return out;
  }

  static std::string diagnostic_to_json(const Diagnostic& d) {
    std::string out = "{\"file\": \"" + json_escape(d.file_path) +
                      "\", \"line\": " + std::to_string(d.range.begin.line) +
                      ", \"column\": " + std::to_string(d.range.begin.column) +
                      ", \"code\": \"" + json_escape(d.code) +
                      "\", \"message\": \"" + json_escape(d.message) + "\"";
    if (!d.hint.empty()) out += ", \"hint\": \"" + json_escape(d.hint) + "\"";
    out += "}";
    return out;
  }

  std::vector<Diagnostic> items_;
};

// 竞技场：编译期全部树/图节点只从这里分配；Compilation 析构时整块释放。
class Arena {
 public:
  Arena() = default;
  Arena(const Arena&) = delete;
  Arena& operator=(const Arena&) = delete;

  template <typename T, typename... Args>
  T* make(Args&&... args) {
    void* mem = allocate(sizeof(T), alignof(T));
    return new (mem) T(std::forward<Args>(args)...);
  }

  void reset() {
    blocks_.clear();
    current_ = nullptr;
    offset_ = 0;
  }

 private:
  static constexpr size_t kBlockSize = 64 * 1024;

  void* allocate(size_t size, size_t alignment) {
    if (current_ == nullptr || offset_ + size + alignment > kBlockSize) {
      blocks_.push_back(std::unique_ptr<char[]>(new char[kBlockSize]));
      current_ = blocks_.back().get();
      offset_ = 0;
    }
    uintptr_t base = reinterpret_cast<uintptr_t>(current_ + offset_);
    uintptr_t aligned = (base + alignment - 1) & ~(alignment - 1);
    offset_ = static_cast<size_t>(aligned - reinterpret_cast<uintptr_t>(current_)) + size;
    return reinterpret_cast<void*>(aligned);
  }

  std::vector<std::unique_ptr<char[]>> blocks_;
  char* current_ = nullptr;
  size_t offset_ = 0;
};

}  // namespace tiedirect
