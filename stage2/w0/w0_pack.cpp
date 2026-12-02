// W0 开工门禁打包工具（第 2 阶段，非产品代码）。
//
// 把已打好补丁的清单（hasCode=true）+ 探针 .so + 最小 DEX 038
// 按第 1 阶段已验证的打包形态组装并签名：assemble_zip（固定顺序、
// 固定 1980-01-01 时间戳、.so STORED + 4096 对齐、classes.dex
// STORED + 4 字节对齐）→ sign_apk（v1 + v2 + v3，tiecc 自研签名器，
// 与 build-apk 同一路）。不做任何新签名逻辑。
//
// 编译（0 警告）：g++ -std=c++17 -Wall -Wextra -Werror -I src w0_pack.cpp
//   src/packaging/zip_writer.cpp src/packaging/signer.cpp
//   src/packaging/bignum.cpp src/packaging/hash_util.cpp
//   src/common/diagnostics.cpp src/common/crypto.cpp -o w0_pack
// 用法：w0_pack <AndroidManifest.xml> <libw0dex.so> <classes.dex>
//        <debug.keystore> <out.apk>
#include <cstdio>
#include <string>
#include <vector>

#include "common/diagnostics.h"
#include "packaging/signer.h"
#include "packaging/zip_writer.h"

namespace {

using namespace tiedirect;

bool ReadFile(const std::string& path, std::vector<uint8_t>* out) {
  FILE* f = fopen(path.c_str(), "rb");
  if (f == nullptr) return false;
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  if (n < 0) {
    fclose(f);
    return false;
  }
  out->resize(static_cast<size_t>(n));
  size_t got = fread(out->data(), 1, out->size(), f);
  fclose(f);
  return got == out->size();
}

bool WriteFile(const std::string& path, const std::vector<uint8_t>& data) {
  FILE* f = fopen(path.c_str(), "wb");
  if (f == nullptr) return false;
  size_t put = fwrite(data.data(), 1, data.size(), f);
  fclose(f);
  return put == data.size();
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 6) {
    fprintf(stderr,
            "usage: %s <AndroidManifest.xml> <libw0dex.so> <classes.dex> "
            "<debug.keystore> <out.apk>\n",
            argv[0]);
    return 2;
  }
  Diagnostics diags;
  std::vector<uint8_t> manifest, so, dex;
  if (!ReadFile(argv[1], &manifest) || !ReadFile(argv[2], &so) ||
      !ReadFile(argv[3], &dex)) {
    fprintf(stderr, "w0_pack: 读输入文件失败\n");
    return 1;
  }
  RsaKeyPair key;
  if (!load_keystore(argv[4], /*password=*/"", &key, diags)) {
    fprintf(stderr, "w0_pack: 读调试密钥失败：%s\n",
            diags.has_errors() ? diags.first_error().message.c_str() : "?");
    return 1;
  }
  std::vector<ZipEntrySpec> entries;
  entries.push_back(ZipEntrySpec{"AndroidManifest.xml", manifest, 8, 1});
  entries.push_back(
      ZipEntrySpec{"lib/arm64-v8a/libw0dex.so", so, 0, 4096});
  entries.push_back(ZipEntrySpec{"classes.dex", dex, 0, 4});
  std::vector<uint8_t> unsigned_zip;
  if (!assemble_zip(entries, &unsigned_zip, diags)) {
    fprintf(stderr, "w0_pack: 组装 ZIP 失败：%s\n",
            diags.has_errors() ? diags.first_error().message.c_str() : "?");
    return 1;
  }
  std::vector<uint8_t> signed_apk = sign_apk(unsigned_zip, key, diags);
  if (signed_apk.empty()) {
    fprintf(stderr, "w0_pack: 签名失败：%s\n",
            diags.has_errors() ? diags.first_error().message.c_str() : "?");
    return 1;
  }
  if (!WriteFile(argv[5], signed_apk)) {
    fprintf(stderr, "w0_pack: 写 %s 失败\n", argv[5]);
    return 1;
  }
  printf("w0_pack: wrote %s (%zu bytes)\n", argv[5], signed_apk.size());
  return 0;
}
