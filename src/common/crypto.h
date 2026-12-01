#pragma once

// SHA-1、SHA-256、Adler-32（DEX 头校验与 APK 签名共用；
// 不引入外部密码库，全部自写；设计 §1.2.1）。

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace tiedirect {

std::array<uint8_t, 20> sha1(const uint8_t* data, size_t len);
std::array<uint8_t, 32> sha256(const uint8_t* data, size_t len);
std::string sha1_hex(const uint8_t* data, size_t len);
std::string sha256_hex(const uint8_t* data, size_t len);
std::string sha1_hex(const std::string& s);
std::string sha256_hex(const std::string& s);

// Adler-32（RFC 1950）：初值 1，模 65521。
uint32_t adler32(const uint8_t* data, size_t len);
uint32_t adler32(const std::string& s);

}  // namespace tiedirect
