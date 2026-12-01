// Reporting helpers over the real `common/diagnostics.h` API
// (manifest-local copy; see binding/diag_util.h for the same shape).
#pragma once

#include <cstdint>
#include <string>

#include "common/diagnostics.h"

namespace tiedirect {
namespace manifest_detail {

inline SourceRange LineRange(uint32_t line) {
  SourceRange r;
  r.begin.line = line == 0 ? 1 : line;
  r.begin.column = 1;
  r.end = r.begin;
  return r;
}

inline void ReportError(Diagnostics& diags, const std::string& code,
                        const std::string& message,
                        const std::string& file_path = "",
                        uint32_t line = 1) {
  Diagnostic d;
  d.level = Diagnostic::Level::Error;
  d.code = code;
  d.message = message;
  d.range = LineRange(line);
  d.file_path = file_path;
  diags.report(std::move(d));
}

inline void ReportWarning(Diagnostics& diags, const std::string& code,
                          const std::string& message,
                          const std::string& file_path = "",
                          uint32_t line = 1) {
  Diagnostic d;
  d.level = Diagnostic::Level::Warning;
  d.code = code;
  d.message = message;
  d.range = LineRange(line);
  d.file_path = file_path;
  diags.report(std::move(d));
}

}  // namespace manifest_detail
}  // namespace tiedirect
