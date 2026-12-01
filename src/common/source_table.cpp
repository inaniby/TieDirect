#include "common/source_table.h"

namespace tiedirect {

uint32_t SourceTable::add_file(std::string path, std::string text) {
  uint32_t id = static_cast<uint32_t>(files_.size());
  SourceFile file;
  file.id = id;
  file.path = std::move(path);
  file.text = std::move(text);
  files_.push_back(std::move(file));
  return id;
}

const SourceFile* SourceTable::find(uint32_t id) const {
  if (id >= files_.size()) return nullptr;
  return &files_[id];
}

std::string SourceTable::file_path(uint32_t id) const {
  const SourceFile* file = find(id);
  return file == nullptr ? std::string() : file->path;
}

}  // namespace tiedirect
