// Minimal big-unsigned integer for RSA key generation and signing
// (self-written; no external crypto library, design A-N24).
// Limbs are uint32_t, little-endian. Division is Knuth Algorithm D;
// modular exponentiation is binary square-and-multiply over it.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tiedirect {
namespace packaging_detail {

class BigUint {
 public:
  BigUint() = default;
  explicit BigUint(uint64_t v);
  static BigUint FromBytes(const uint8_t* data, size_t len);  // big-endian
  static BigUint FromHex(const std::string& hex);
  std::vector<uint8_t> ToBytes() const;              // big-endian, no leading 0
  std::vector<uint8_t> ToBytesFixed(size_t len) const;  // big-endian, padded
  std::string ToHex() const;
  bool IsZero() const { return limbs_.empty(); }
  bool IsEven() const { return limbs_.empty() || (limbs_[0] & 1) == 0; }
  int BitLength() const;
  bool Bit(int i) const;

  int Compare(const BigUint& o) const;  // -1, 0, 1
  bool operator==(const BigUint& o) const { return Compare(o) == 0; }
  bool operator<(const BigUint& o) const { return Compare(o) < 0; }

  BigUint Add(const BigUint& o) const;
  BigUint Sub(const BigUint& o) const;  // requires *this >= o
  BigUint Mul(const BigUint& o) const;
  // Division: quotient + remainder (Knuth Algorithm D).
  void DivMod(const BigUint& d, BigUint* q, BigUint* r) const;
  BigUint Mod(const BigUint& m) const;
  BigUint ModMul(const BigUint& o, const BigUint& m) const;
  BigUint ModPow(const BigUint& e, const BigUint& m) const;
  // Modular inverse (extended Euclid); requires gcd(a, m) == 1.
  // Returns false when no inverse exists.
  static bool ModInverse(const BigUint& a, const BigUint& m, BigUint* out);

  BigUint ShlBits(int n) const;
  BigUint ShrBits(int n) const;

 private:
  std::vector<uint32_t> limbs_;  // little-endian, no trailing zero limbs
  void Normalize();
  friend BigUint RandomOdd(int bits);
};

// Random odd integer with exactly `bits` bits (top bit set), from
// /dev/urandom.
BigUint RandomOdd(int bits);
// Miller-Rabin probable-prime test (bases 2..37 + a few more).
bool IsProbablePrime(const BigUint& n, int rounds);
// Generate a prime with exactly `bits` bits.
BigUint GeneratePrime(int bits);

}  // namespace packaging_detail
}  // namespace tiedirect
