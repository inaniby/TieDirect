// BigUint: schoolbook mul + Knuth Algorithm D division.
#include "packaging/bignum.h"

#include <fcntl.h>
#include <unistd.h>

#include <cstring>

namespace tiedirect {
namespace packaging_detail {

void BigUint::Normalize() {
  while (!limbs_.empty() && limbs_.back() == 0) limbs_.pop_back();
}

BigUint::BigUint(uint64_t v) {
  if (v == 0) return;
  limbs_.push_back(static_cast<uint32_t>(v & 0xFFFFFFFFu));
  if (v >> 32) limbs_.push_back(static_cast<uint32_t>(v >> 32));
}

BigUint BigUint::FromBytes(const uint8_t* data, size_t len) {
  BigUint r;
  size_t i = 0;
  while (i < len && data[i] == 0) ++i;  // skip leading zeros
  size_t nbytes = len - i;
  size_t nlimbs = (nbytes + 3) / 4;
  r.limbs_.assign(nlimbs, 0);
  for (size_t k = 0; k < nbytes; ++k) {
    size_t byte_idx = len - 1 - k;
    r.limbs_[k / 4] |= static_cast<uint32_t>(data[byte_idx]) << ((k % 4) * 8);
  }
  r.Normalize();
  return r;
}

BigUint BigUint::FromHex(const std::string& hex) {
  BigUint r;
  for (char c : hex) {
    int d = (c >= '0' && c <= '9') ? c - '0'
            : (c >= 'a' && c <= 'f') ? c - 'a' + 10
            : (c >= 'A' && c <= 'F') ? c - 'A' + 10
                                     : -1;
    if (d < 0) continue;
    r = r.Mul(BigUint(16)).Add(BigUint(static_cast<uint64_t>(d)));
  }
  return r;
}

std::vector<uint8_t> BigUint::ToBytes() const {
  if (limbs_.empty()) return {0};
  std::vector<uint8_t> out;
  for (size_t i = limbs_.size(); i-- > 0;) {
    uint32_t w = limbs_[i];
    for (int b = 3; b >= 0; --b) {
      uint8_t byte = static_cast<uint8_t>((w >> (b * 8)) & 0xFF);
      if (!out.empty() || byte != 0) out.push_back(byte);
    }
  }
  if (out.empty()) out.push_back(0);
  return out;
}

std::vector<uint8_t> BigUint::ToBytesFixed(size_t len) const {
  std::vector<uint8_t> raw = ToBytes();
  if (raw.size() > len) return raw;  // cannot truncate; caller error
  std::vector<uint8_t> out(len - raw.size(), 0);
  out.insert(out.end(), raw.begin(), raw.end());
  return out;
}

std::string BigUint::ToHex() const {
  static const char kHex[] = "0123456789abcdef";
  std::vector<uint8_t> b = ToBytes();
  std::string out;
  for (uint8_t byte : b) {
    out += kHex[byte >> 4];
    out += kHex[byte & 0xF];
  }
  return out;
}

int BigUint::BitLength() const {
  if (limbs_.empty()) return 0;
  uint32_t top = limbs_.back();
  int bits = 32 * static_cast<int>(limbs_.size() - 1);
  while (top) {
    ++bits;
    top >>= 1;
  }
  return bits;
}

bool BigUint::Bit(int i) const {
  if (i < 0) return false;
  size_t limb = static_cast<size_t>(i) / 32;
  if (limb >= limbs_.size()) return false;
  return (limbs_[limb] >> (i % 32)) & 1;
}

int BigUint::Compare(const BigUint& o) const {
  if (limbs_.size() != o.limbs_.size())
    return limbs_.size() < o.limbs_.size() ? -1 : 1;
  for (size_t i = limbs_.size(); i-- > 0;) {
    if (limbs_[i] != o.limbs_[i])
      return limbs_[i] < o.limbs_[i] ? -1 : 1;
  }
  return 0;
}

BigUint BigUint::Add(const BigUint& o) const {
  BigUint r;
  size_t n = std::max(limbs_.size(), o.limbs_.size());
  r.limbs_.assign(n + 1, 0);
  uint64_t carry = 0;
  for (size_t i = 0; i < n; ++i) {
    uint64_t a = i < limbs_.size() ? limbs_[i] : 0;
    uint64_t b = i < o.limbs_.size() ? o.limbs_[i] : 0;
    uint64_t sum = a + b + carry;
    r.limbs_[i] = static_cast<uint32_t>(sum & 0xFFFFFFFFu);
    carry = sum >> 32;
  }
  r.limbs_[n] = static_cast<uint32_t>(carry);
  r.Normalize();
  return r;
}

BigUint BigUint::Sub(const BigUint& o) const {
  BigUint r;
  r.limbs_.assign(limbs_.size(), 0);
  int64_t borrow = 0;
  for (size_t i = 0; i < limbs_.size(); ++i) {
    int64_t a = limbs_[i];
    int64_t b = i < o.limbs_.size() ? o.limbs_[i] : 0;
    int64_t diff = a - b - borrow;
    if (diff < 0) {
      diff += (int64_t(1) << 32);
      borrow = 1;
    } else {
      borrow = 0;
    }
    r.limbs_[i] = static_cast<uint32_t>(diff);
  }
  r.Normalize();
  return r;
}

BigUint BigUint::Mul(const BigUint& o) const {
  if (IsZero() || o.IsZero()) return BigUint();
  BigUint r;
  r.limbs_.assign(limbs_.size() + o.limbs_.size(), 0);
  for (size_t i = 0; i < limbs_.size(); ++i) {
    uint64_t carry = 0;
    for (size_t j = 0; j < o.limbs_.size(); ++j) {
      uint64_t cur = static_cast<uint64_t>(r.limbs_[i + j]) +
                     static_cast<uint64_t>(limbs_[i]) * o.limbs_[j] + carry;
      r.limbs_[i + j] = static_cast<uint32_t>(cur & 0xFFFFFFFFu);
      carry = cur >> 32;
    }
    size_t k = i + o.limbs_.size();
    while (carry) {
      uint64_t cur = static_cast<uint64_t>(r.limbs_[k]) + carry;
      r.limbs_[k] = static_cast<uint32_t>(cur & 0xFFFFFFFFu);
      carry = cur >> 32;
      ++k;
    }
  }
  r.Normalize();
  return r;
}

BigUint BigUint::ShlBits(int n) const {
  if (IsZero() || n == 0) {
    // NOTE: callers (notably DivMod) rely on results being normalized
    // (no trailing zero limbs); *this is normalized by construction,
    // but return a normalized copy to stay safe.
    BigUint r = *this;
    r.Normalize();
    return r;
  }
  int limbs = n / 32;
  int bits = n % 32;
  BigUint r;
  r.limbs_.assign(limbs_.size() + limbs + 1, 0);
  for (size_t i = 0; i < limbs_.size(); ++i) {
    uint64_t v = static_cast<uint64_t>(limbs_[i]) << bits;
    r.limbs_[i + limbs] |= static_cast<uint32_t>(v & 0xFFFFFFFFu);
    r.limbs_[i + limbs + 1] |= static_cast<uint32_t>(v >> 32);
  }
  r.Normalize();
  return r;
}

BigUint BigUint::ShrBits(int n) const {
  if (n == 0) {
    BigUint r = *this;
    r.Normalize();
    return r;
  }
  int limbs = n / 32;
  int bits = n % 32;
  if (static_cast<size_t>(limbs) >= limbs_.size()) return BigUint();
  BigUint r;
  r.limbs_.assign(limbs_.size() - limbs, 0);
  for (size_t i = 0; i < r.limbs_.size(); ++i) {
    uint32_t lo = limbs_[i + limbs] >> bits;
    uint32_t hi = 0;
    if (bits != 0 && i + limbs + 1 < limbs_.size())
      hi = limbs_[i + limbs + 1] << (32 - bits);
    r.limbs_[i] = lo | hi;
  }
  r.Normalize();
  return r;
}

void BigUint::DivMod(const BigUint& d, BigUint* q, BigUint* r) const {
  if (d.IsZero()) {
    *q = BigUint();
    *r = *this;
    return;
  }
  if (Compare(d) < 0) {
    *q = BigUint();
    *r = *this;
    return;
  }
  if (d.limbs_.size() == 1) {
    // Single-limb divisor: short division.
    uint64_t rem = 0;
    BigUint quot;
    quot.limbs_.assign(limbs_.size(), 0);
    for (size_t i = limbs_.size(); i-- > 0;) {
      uint64_t cur = (rem << 32) | limbs_[i];
      quot.limbs_[i] = static_cast<uint32_t>(cur / d.limbs_[0]);
      rem = cur % d.limbs_[0];
    }
    quot.Normalize();
    *q = quot;
    *r = BigUint(rem);
    return;
  }
  // Knuth Algorithm D.
  const uint64_t kBase = uint64_t(1) << 32;
  int shift = 0;
  {
    uint32_t top = d.limbs_.back();
    while ((top & 0x80000000u) == 0) {
      top <<= 1;
      ++shift;
    }
  }
  BigUint u = ShlBits(shift);
  BigUint v = d.ShlBits(shift);
  size_t n = v.limbs_.size();
  size_t m = u.limbs_.size() - n;
  // Ensure u has m+n+1 limbs (pad with a zero top limb).
  u.limbs_.resize(m + n + 1, 0);
  BigUint quot;
  quot.limbs_.assign(m + 1, 0);
  for (size_t j = m + 1; j-- > 0;) {
    // qhat = (u[j+n]*B + u[j+n-1]) / v[n-1]
    uint64_t numerator =
        (static_cast<uint64_t>(u.limbs_[j + n]) << 32) | u.limbs_[j + n - 1];
    uint64_t qhat = numerator / v.limbs_[n - 1];
    uint64_t rhat = numerator % v.limbs_[n - 1];
    for (;;) {
      if (qhat >= kBase ||
          qhat * v.limbs_[n - 2] >
              ((rhat << 32) | u.limbs_[j + n - 2])) {
        --qhat;
        rhat += v.limbs_[n - 1];
        if (rhat < kBase) continue;
      }
      break;
    }
    // Multiply and subtract: u -= qhat * v << (32*j).
    int64_t borrow = 0;
    uint64_t carry = 0;
    for (size_t i = 0; i < n; ++i) {
      uint64_t p = qhat * v.limbs_[i] + carry;
      carry = p >> 32;
      int64_t diff = static_cast<int64_t>(u.limbs_[i + j]) -
                     static_cast<int64_t>(p & 0xFFFFFFFFu) - borrow;
      if (diff < 0) {
        diff += static_cast<int64_t>(kBase);
        borrow = 1;
      } else {
        borrow = 0;
      }
      u.limbs_[i + j] = static_cast<uint32_t>(diff);
    }
    uint64_t subtrahend = carry + static_cast<uint64_t>(borrow);
    bool need_addback = subtrahend > u.limbs_[j + n];
    u.limbs_[j + n] =
        static_cast<uint32_t>(u.limbs_[j + n] - subtrahend);
    if (need_addback) {
      // qhat was one too big: add back v.
      --qhat;
      uint64_t c = 0;
      for (size_t i = 0; i < n; ++i) {
        uint64_t sum = static_cast<uint64_t>(u.limbs_[i + j]) +
                       v.limbs_[i] + c;
        u.limbs_[i + j] = static_cast<uint32_t>(sum & 0xFFFFFFFFu);
        c = sum >> 32;
      }
      u.limbs_[j + n] =
          static_cast<uint32_t>(u.limbs_[j + n] + c);
    }
    quot.limbs_[j] = static_cast<uint32_t>(qhat);
  }
  quot.Normalize();
  *q = quot;
  *r = u.ShrBits(shift);
}

BigUint BigUint::Mod(const BigUint& m) const {
  BigUint q, r;
  DivMod(m, &q, &r);
  return r;
}

BigUint BigUint::ModMul(const BigUint& o, const BigUint& m) const {
  return Mul(o).Mod(m);
}

BigUint BigUint::ModPow(const BigUint& e, const BigUint& m) const {
  BigUint result(1);
  BigUint base = Mod(m);
  int bits = e.BitLength();
  for (int i = 0; i < bits; ++i) {
    if (e.Bit(i)) result = result.ModMul(base, m);
    if (i + 1 < bits) base = base.ModMul(base, m);
  }
  return result;
}

bool BigUint::ModInverse(const BigUint& a, const BigUint& m, BigUint* out) {
  // Extended Euclid with signed coefficients (sign + magnitude).
  // Uses __int128-free arbitrary precision via BigUint + sign flags.
  struct Signed {
    bool neg = false;
    BigUint mag;
  };
  auto s_add = [](const Signed& x, const Signed& y) {
    Signed r;
    if (x.neg == y.neg) {
      r.neg = x.neg;
      r.mag = x.mag.Add(y.mag);
    } else if (x.mag.Compare(y.mag) >= 0) {
      r.neg = x.neg;
      r.mag = x.mag.Sub(y.mag);
    } else {
      r.neg = y.neg;
      r.mag = y.mag.Sub(x.mag);
    }
    if (r.mag.IsZero()) r.neg = false;
    return r;
  };
  auto s_mul_small = [](const Signed& x, const BigUint& k) {
    Signed r;
    r.neg = x.neg;
    r.mag = x.mag.Mul(k);
    if (r.mag.IsZero()) r.neg = false;
    return r;
  };
  Signed old_r{false, a};
  Signed r{false, m};
  Signed old_s{false, BigUint(1)};
  Signed s{false, BigUint(0)};
  while (!r.mag.IsZero()) {
    BigUint q, rem;
    old_r.mag.DivMod(r.mag, &q, &rem);
    Signed next_r = old_r;
    // new r = old_r - q * r  (magnitudes: old_r.mag >= r.mag * q by construction)
    Signed q_r = s_mul_small(r, q);
    Signed new_r;
    new_r.neg = false;
    new_r.mag = old_r.mag.Sub(q_r.mag);
    if (new_r.mag.IsZero()) new_r.neg = false;
    old_r = r;
    r = new_r;
    // new_s = old_s - q*s.
    Signed qs = s_mul_small(s, q);
    if (!qs.mag.IsZero()) qs.neg = !qs.neg;
    Signed next_s = s_add(old_s, qs);
    old_s = s;
    s = next_s;
    (void)next_r;
  }
  if (old_r.mag.Compare(BigUint(1)) != 0) return false;
  Signed inv = old_s;
  if (inv.neg) inv.mag = m.Sub(inv.mag);
  *out = inv.mag.Mod(m);
  return true;
}

BigUint RandomOdd(int bits) {
  int nbytes = (bits + 7) / 8;
  std::vector<uint8_t> buf(nbytes);
  int fd = open("/dev/urandom", O_RDONLY);
  if (fd < 0) return BigUint(0);
  size_t got = 0;
  while (got < buf.size()) {
    ssize_t n = read(fd, buf.data() + got, buf.size() - got);
    if (n <= 0) break;
    got += static_cast<size_t>(n);
  }
  close(fd);
  BigUint r = BigUint::FromBytes(buf.data(), buf.size());
  // Set top bit (exact bit length) and low bit (odd).
  int excess = nbytes * 8 - bits;
  if (excess > 0) {
    // Clear bits above `bits` (big-endian first byte).
    std::vector<uint8_t> bytes = r.ToBytesFixed(nbytes);
    bytes[0] &= static_cast<uint8_t>(0xFF >> excess);
    r = BigUint::FromBytes(bytes.data(), bytes.size());
  }
  if (r.BitLength() < bits) {
    r = r.Add(BigUint(1).ShlBits(bits - 1));
  }
  // Force odd.
  if (r.IsEven()) r = r.Add(BigUint(1));
  return r;
}

bool IsProbablePrime(const BigUint& n, int rounds) {
  if (n.Compare(BigUint(2)) < 0) return false;
  if (n.Compare(BigUint(2)) == 0 || n.Compare(BigUint(3)) == 0) return true;
  if (n.IsEven()) return false;
  // Trial division by small primes first.
  static const int kSmallPrimes[] = {3, 5, 7, 11, 13, 17, 19, 23, 29, 31,
                                     37, 41, 43, 47, 53, 59, 61, 67, 71, 73,
                                     79, 83, 89, 97, 101, 103, 107, 109, 113};
  for (int p : kSmallPrimes) {
    BigUint q, rem;
    n.DivMod(BigUint(static_cast<uint64_t>(p)), &q, &rem);
    if (rem.IsZero()) return n.Compare(BigUint(static_cast<uint64_t>(p))) == 0;
  }
  BigUint n_minus_1 = n.Sub(BigUint(1));
  BigUint d = n_minus_1;
  int s = 0;
  while (d.IsEven()) {
    d = d.ShrBits(1);
    ++s;
  }
  static const int kBases[] = {2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37};
  int use_rounds = std::min(rounds, 12);
  for (int i = 0; i < use_rounds; ++i) {
    BigUint a(static_cast<uint64_t>(kBases[i]));
    BigUint x = a.ModPow(d, n);
    if (x.Compare(BigUint(1)) == 0 || x.Compare(n_minus_1) == 0) continue;
    bool composite = true;
    for (int j = 1; j < s; ++j) {
      x = x.ModMul(x, n);
      if (x.Compare(n_minus_1) == 0) {
        composite = false;
        break;
      }
      if (x.Compare(BigUint(1)) == 0) return false;
    }
    if (composite) return false;
  }
  return true;
}

BigUint GeneratePrime(int bits) {
  for (;;) {
    BigUint cand = RandomOdd(bits);
    if (cand.BitLength() != bits) continue;
    if (IsProbablePrime(cand, 8)) return cand;
  }
}

}  // namespace packaging_detail
}  // namespace tiedirect
