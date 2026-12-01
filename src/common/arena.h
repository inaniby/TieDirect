#pragma once

// 竞技场分配器：编译期所有树/图节点只从 arena 分配，Compilation 析构时
// 整块释放，不逐节点析构（设计 §1.2.1）。
// 注意：节点内含的 std::vector / std::string 仍在堆上分配各自的缓冲；
// reset() 只回收 arena 块本身，不调用节点析构函数——按设计，arena
// 节点的析构不在编译流程内使用。

#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace tiedirect {

class Arena {
 public:
  Arena() = default;
  Arena(const Arena&) = delete;
  Arena& operator=(const Arena&) = delete;
  Arena(Arena&& other) noexcept
      : blocks_(std::move(other.blocks_)),
        cursor_(other.cursor_),
        end_(other.end_) {
    other.cursor_ = nullptr;
    other.end_ = nullptr;
  }
  Arena& operator=(Arena&& other) noexcept {
    if (this != &other) {
      blocks_ = std::move(other.blocks_);
      cursor_ = other.cursor_;
      end_ = other.end_;
      other.cursor_ = nullptr;
      other.end_ = nullptr;
    }
    return *this;
  }

  template <typename T, typename... Args>
  T* make(Args&&... args) {
    void* mem = allocate(sizeof(T), alignof(T));
    return new (mem) T(std::forward<Args>(args)...);
  }

  // 整个 Compilation 结束时调用：丢弃全部块。
  void reset() {
    blocks_.clear();
    cursor_ = nullptr;
    end_ = nullptr;
  }

  size_t block_count() const { return blocks_.size(); }

 private:
  static constexpr size_t kBlockSize = 65536;

  void* allocate(size_t size, size_t align) {
    if (align == 0) align = 1;
    uintptr_t cur = reinterpret_cast<uintptr_t>(cursor_);
    uintptr_t aligned = (cur + align - 1) & ~(align - 1);
    if (cursor_ == nullptr || aligned + size > reinterpret_cast<uintptr_t>(end_)) {
      size_t block_size = kBlockSize;
      if (size + align > block_size) block_size = size + align;
      auto block = std::make_unique<char[]>(block_size);
      cursor_ = block.get();
      end_ = cursor_ + block_size;
      blocks_.push_back(std::move(block));
      aligned = reinterpret_cast<uintptr_t>(cursor_);
    }
    cursor_ = reinterpret_cast<char*>(aligned + size);
    return reinterpret_cast<void*>(aligned);
  }

  std::vector<std::unique_ptr<char[]>> blocks_;
  char* cursor_ = nullptr;
  char* end_ = nullptr;
};

}  // namespace tiedirect
