#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace amiga {

/// Native MC68881/MC68882 80-bit IEEE-754 Extended Precision floating-point value.
/// Layout matches 68882 internal registers: 1-bit sign, 15-bit biased exponent (bias 16383),
/// and 64-bit significand with explicit integer bit (bit 63).
struct Float80 {
    uint16_t exp_sign = 0;  // bit 15 = sign, bits 14..0 = exponent (0..0x7FFF)
    uint64_t mant = 0;      // bit 63 = explicit integer bit (j-bit)

    static constexpr int32_t kExpBias = 16383;
    static constexpr uint16_t kExpMask = 0x7FFFu;
    static constexpr uint16_t kSignMask = 0x8000u;

    constexpr bool sign() const { return (exp_sign & kSignMask) != 0; }
    constexpr uint16_t exp() const { return static_cast<uint16_t>(exp_sign & kExpMask); }
    constexpr bool is_zero() const { return exp() == 0 && mant == 0; }
    constexpr bool is_inf() const { return exp() == 0x7FFFu && (mant & 0x7FFFFFFFFFFFFFFFull) == 0; }
    constexpr bool is_nan() const { return exp() == 0x7FFFu && (mant & 0x7FFFFFFFFFFFFFFFull) != 0; }
    constexpr bool is_snan() const { return is_nan() && (mant & 0x4000000000000000ull) == 0; }
    constexpr bool is_qnan() const { return is_nan() && (mant & 0x4000000000000000ull) != 0; }
    constexpr bool is_finite() const { return exp() != 0x7FFFu; }

    static constexpr Float80 zero(bool neg = false) {
        return {static_cast<uint16_t>(neg ? kSignMask : 0u), 0ull};
    }
    static constexpr Float80 inf(bool neg = false) {
        return {static_cast<uint16_t>((neg ? kSignMask : 0u) | 0x7FFFu), 0x8000000000000000ull};
    }
    static constexpr Float80 qnan(bool neg = false) {
        return {static_cast<uint16_t>((neg ? kSignMask : 0u) | 0x7FFFu), 0xFFFFFFFFFFFFFFFFull};
    }
    static constexpr Float80 make(bool neg, uint16_t exp_val, uint64_t m) {
        return {static_cast<uint16_t>((neg ? kSignMask : 0u) | (exp_val & kExpMask)), m};
    }

    static inline int fpcr_prec(uint32_t fpcr) { return static_cast<int>((fpcr >> 6) & 0x3u); }
    static inline int fpcr_rnd(uint32_t fpcr) { return static_cast<int>((fpcr >> 4) & 0x3u); }

    static constexpr Float80 from_ext96(uint32_t hi, uint64_t m) {
        const bool neg = (hi & 0x80000000u) != 0;
        const uint16_t e = static_cast<uint16_t>((hi >> 16) & 0x7FFFu);
        return make(neg, e, m);
    }

    constexpr void to_ext96(uint32_t& out_hi, uint64_t& out_mant) const {
        out_hi = (static_cast<uint32_t>(exp_sign) << 16);
        out_mant = mant;
    }

    static inline Float80 from_int64(int64_t v) {
        if (v == 0) return zero(false);
        const bool neg = v < 0;
        const uint64_t mag = neg ? (static_cast<uint64_t>(-(v + 1)) + 1ull) : static_cast<uint64_t>(v);
        const int lz = __builtin_clzll(mag);
        const uint16_t e = static_cast<uint16_t>(kExpBias + 63 - lz);
        return make(neg, e, mag << lz);
    }

    static inline Float80 from_int32(int32_t v) {
        return from_int64(static_cast<int64_t>(v));
    }

    static inline Float80 from_float(float f) {
        uint32_t bits = 0;
        std::memcpy(&bits, &f, sizeof(bits));
        const bool neg = (bits >> 31) != 0;
        const uint32_t e = (bits >> 23) & 0xFFu;
        const uint32_t frac = bits & 0x7FFFFFu;
        if (e == 0 && frac == 0) return zero(neg);
        if (e == 0xFFu) return frac ? qnan(neg) : inf(neg);
        if (e == 0) {
            const int lz = __builtin_clz(frac) - 8;  // shift to bit 23
            const uint64_t m = static_cast<uint64_t>(frac) << (40 + lz);
            const int32_t ext_e = kExpBias - 126 - lz;
            return make(neg, static_cast<uint16_t>(ext_e), m);
        }
        const uint64_t m = 0x8000000000000000ull | (static_cast<uint64_t>(frac) << 40);
        return make(neg, static_cast<uint16_t>(e - 127 + kExpBias), m);
    }

    static inline Float80 from_double(double d) {
        uint64_t bits = 0;
        std::memcpy(&bits, &d, sizeof(bits));
        const bool neg = (bits >> 63) != 0;
        const uint32_t e = static_cast<uint32_t>((bits >> 52) & 0x7FFu);
        const uint64_t frac = bits & 0x000FFFFFFFFFFFFFull;
        if (e == 0 && frac == 0) return zero(neg);
        if (e == 0x7FFu) return frac ? qnan(neg) : inf(neg);
        if (e == 0) {
            const int lz = __builtin_clzll(frac) - 11;
            const uint64_t m = frac << (11 + lz);
            const int32_t ext_e = kExpBias - 1022 - lz;
            return make(neg, static_cast<uint16_t>(ext_e), m);
        }
        const uint64_t m = 0x8000000000000000ull | (frac << 11);
        return make(neg, static_cast<uint16_t>(e - 1023 + kExpBias), m);
    }

    /// Normalize and round a 64-bit significand + 64-bit remainder (guard/round/sticky)
    /// according to FPCR precision (0=ext, 1=single, 2=double) and rounding mode (0=RN,1=RZ,2=RM,3=RP).
    static inline Float80 round_and_pack(bool neg, int32_t e, uint64_t m, uint64_t rem,
                                         int prec, int rnd) {
        if (m == 0 && rem == 0) {
            return zero(rnd == 2 ? true : false);
        }
        // Normalize m (with bits shifted in from rem if needed)
        if (m == 0) {
            m = rem;
            rem = 0;
            e -= 64;
        }
        const int lz = __builtin_clzll(m);
        if (lz > 0) {
            m = (m << lz) | (rem >> (64 - lz));
            rem <<= lz;
            e -= lz;
        }
        // Subnormal handling
        if (e <= 0) {
            const int shift = 1 - e;
            if (shift >= 64) {
                const bool sticky = (m != 0) || (rem != 0);
                m = 0;
                rem = sticky ? 1ull : 0ull;
                e = 0;
            } else {
                const uint64_t lost = (m << (64 - shift)) | (rem ? 1ull : 0ull);
                m >>= shift;
                rem = lost;
                e = 0;
            }
        }

        // Precision mask: ext=64 bits, single=24 bits (40 low bits rounded), double=53 bits (11 low bits rounded)
        const int drop_bits = (prec == 1) ? 40 : ((prec == 2) ? 11 : 0);
        bool guard = false;
        bool sticky = false;
        if (drop_bits == 0) {
            guard = (rem >> 63) != 0;
            sticky = (rem & 0x7FFFFFFFFFFFFFFFull) != 0;
        } else {
            const uint64_t mask = (1ull << drop_bits) - 1ull;
            const uint64_t low = m & mask;
            guard = ((low >> (drop_bits - 1)) & 1ull) != 0;
            sticky = ((low & ((1ull << (drop_bits - 1)) - 1ull)) != 0) || (rem != 0);
            m &= ~mask;
        }

        const uint64_t lsb_bit = 1ull << drop_bits;
        const bool lsb = (m & lsb_bit) != 0;
        bool round_up = false;
        switch (rnd) {
            case 0: round_up = guard && (sticky || lsb); break;           // RN
            case 1: round_up = false; break;                               // RZ
            case 2: round_up = neg && (guard || sticky); break;            // RM (-inf)
            case 3: round_up = !neg && (guard || sticky); break;           // RP (+inf)
            default: break;
        }

        if (round_up) {
            const uint64_t old_m = m;
            m += lsb_bit;
            if (m < old_m) {  // carry out of bit 63
                m = 0x8000000000000000ull;
                ++e;
            }
            if (e == 0 && (m & 0x8000000000000000ull) != 0) {
                e = 1;
            }
        }

        if (e >= 0x7FFF) {
            if (rnd == 1 || (rnd == 2 && !neg) || (rnd == 3 && neg)) {
                return make(neg, 0x7FFE, 0xFFFFFFFFFFFFFFFFull & ~((1ull << drop_bits) - 1ull));
            }
            return inf(neg);
        }
        if (m == 0) return zero(neg);
        return make(neg, static_cast<uint16_t>(e), m);
    }

    inline Float80 rounded(int prec, int rnd) const {
        if (!is_finite() || is_zero()) return *this;
        if (prec == 0) return *this;
        return round_and_pack(sign(), exp(), mant, 0, prec, rnd);
    }

    inline double to_double(uint32_t fpcr = 0) const {
        if (is_nan()) return std::numeric_limits<double>::quiet_NaN();
        if (is_inf()) return sign() ? -std::numeric_limits<double>::infinity()
                                    : std::numeric_limits<double>::infinity();
        if (is_zero()) return sign() ? -0.0 : 0.0;
        const Float80 r = round_and_pack(sign(), exp(), mant, 0, 2, fpcr_rnd(fpcr));
        if (r.is_inf()) return sign() ? -std::numeric_limits<double>::infinity()
                                      : std::numeric_limits<double>::infinity();
        const int32_t e = static_cast<int32_t>(r.exp()) - kExpBias + 1023;
        if (e <= 0) {
            const double val = std::ldexp(static_cast<double>(r.mant), static_cast<int>(r.exp()) - kExpBias - 63);
            return r.sign() ? -val : val;
        }
        if (e >= 0x7FF) {
            return r.sign() ? -std::numeric_limits<double>::infinity()
                            : std::numeric_limits<double>::infinity();
        }
        const uint64_t frac = (r.mant >> 11) & 0x000FFFFFFFFFFFFFull;
        const uint64_t bits = (r.sign() ? (1ull << 63) : 0ull) | (static_cast<uint64_t>(e) << 52) | frac;
        double d = 0.0;
        std::memcpy(&d, &bits, sizeof(d));
        return d;
    }

    inline float to_float(uint32_t fpcr = 0) const {
        if (is_nan()) return std::numeric_limits<float>::quiet_NaN();
        if (is_inf()) return sign() ? -std::numeric_limits<float>::infinity()
                                    : std::numeric_limits<float>::infinity();
        if (is_zero()) return sign() ? -0.0f : 0.0f;
        const Float80 r = round_and_pack(sign(), exp(), mant, 0, 1, fpcr_rnd(fpcr));
        if (r.is_inf()) return sign() ? -std::numeric_limits<float>::infinity()
                                      : std::numeric_limits<float>::infinity();
        const int32_t e = static_cast<int32_t>(r.exp()) - kExpBias + 127;
        if (e <= 0) {
            const float val = static_cast<float>(std::ldexp(static_cast<double>(r.mant), static_cast<int>(r.exp()) - kExpBias - 63));
            return r.sign() ? -val : val;
        }
        if (e >= 0xFF) {
            return r.sign() ? -std::numeric_limits<float>::infinity()
                            : std::numeric_limits<float>::infinity();
        }
        const uint32_t frac = static_cast<uint32_t>((r.mant >> 40) & 0x7FFFFFu);
        const uint32_t bits = (r.sign() ? (1u << 31) : 0u) | (static_cast<uint32_t>(e) << 23) | frac;
        float f = 0.0f;
        std::memcpy(&f, &bits, sizeof(f));
        return f;
    }

    inline int64_t to_int64(uint32_t fpcr = 0) const {
        if (is_nan() || is_inf()) return sign() ? INT64_MIN : INT64_MAX;
        if (is_zero()) return 0;
        const Float80 r = fint(*this, fpcr_rnd(fpcr));
        if (r.is_zero()) return 0;
        const int32_t e = static_cast<int32_t>(r.exp()) - kExpBias;
        if (e < 0) return 0;
        if (e >= 63) {
            if (r.sign() && e == 63 && r.mant == 0x8000000000000000ull) return INT64_MIN;
            return r.sign() ? INT64_MIN : INT64_MAX;
        }
        const uint64_t mag = r.mant >> (63 - e);
        return r.sign() ? -static_cast<int64_t>(mag) : static_cast<int64_t>(mag);
    }

    inline int32_t to_int32(uint32_t fpcr = 0) const {
        const int64_t v = to_int64(fpcr);
        if (v > INT32_MAX) return INT32_MAX;
        if (v < INT32_MIN) return INT32_MIN;
        return static_cast<int32_t>(v);
    }

    static constexpr Float80 fabs(Float80 a) {
        return {static_cast<uint16_t>(a.exp_sign & kExpMask), a.mant};
    }
    static constexpr Float80 fneg(Float80 a) {
        return {static_cast<uint16_t>(a.exp_sign ^ kSignMask), a.mant};
    }

    static inline Float80 fint(Float80 a, int rnd) {
        if (!a.is_finite() || a.is_zero()) return a;
        const int32_t e = static_cast<int32_t>(a.exp()) - kExpBias;
        if (e >= 63) return a;
        if (e < 0) {
            bool round_up = false;
            switch (rnd) {
                case 0: round_up = (e == -1) && ((a.mant & 0x7FFFFFFFFFFFFFFFull) != 0); break;
                case 1: round_up = false; break;
                case 2: round_up = a.sign(); break;
                case 3: round_up = !a.sign(); break;
                default: break;
            }
            return round_up ? make(a.sign(), kExpBias, 0x8000000000000000ull) : zero(a.sign());
        }
        const int frac_bits = 63 - e;
        const uint64_t mask = (1ull << frac_bits) - 1ull;
        const uint64_t frac = a.mant & mask;
        uint64_t m = a.mant & ~mask;
        if (frac == 0) return a;
        const bool guard = ((frac >> (frac_bits - 1)) & 1ull) != 0;
        const bool sticky = (frac & ((1ull << (frac_bits - 1)) - 1ull)) != 0;
        const bool lsb = (m & (1ull << frac_bits)) != 0;
        bool round_up = false;
        switch (rnd) {
            case 0: round_up = guard && (sticky || lsb); break;
            case 1: round_up = false; break;
            case 2: round_up = a.sign(); break;
            case 3: round_up = !a.sign(); break;
            default: break;
        }
        uint16_t new_exp = a.exp();
        if (round_up) {
            const uint64_t old_m = m;
            m += (1ull << frac_bits);
            if (m < old_m) {
                m = 0x8000000000000000ull;
                ++new_exp;
            }
        }
        return make(a.sign(), new_exp, m);
    }

    static inline Float80 add(Float80 a, Float80 b, uint32_t fpcr = 0) {
        if (a.is_nan() || b.is_nan()) return qnan();
        const int prec = fpcr_prec(fpcr);
        const int rnd = fpcr_rnd(fpcr);
        if (a.is_inf()) {
            if (b.is_inf() && a.sign() != b.sign()) return qnan();
            return a;
        }
        if (b.is_inf()) return b;
        if (a.is_zero() && b.is_zero()) {
            return zero((a.sign() && b.sign()) || (a.sign() != b.sign() && rnd == 2));
        }
        if (a.is_zero()) return b.rounded(prec, rnd);
        if (b.is_zero()) return a.rounded(prec, rnd);

        int32_t ea = a.exp() == 0 ? 1 : a.exp();
        int32_t eb = b.exp() == 0 ? 1 : b.exp();
        uint64_t ma = a.mant;
        uint64_t mb = b.mant;
        bool sa = a.sign();
        bool sb = b.sign();

        // Ensure |a| >= |b|
        if (ea < eb || (ea == eb && ma < mb)) {
            std::swap(ea, eb);
            std::swap(ma, mb);
            std::swap(sa, sb);
        }

        const int32_t diff = ea - eb;
        uint64_t rem_b = 0;
        if (diff >= 128) {
            mb = 0;
            rem_b = 1;
        } else if (diff >= 64) {
            const int s = diff - 64;
            rem_b = (s == 0) ? mb : ((mb >> s) | ((mb << (64 - s)) ? 1ull : 0ull));
            mb = 0;
        } else if (diff > 0) {
            rem_b = mb << (64 - diff);
            mb >>= diff;
        }

        if (sa == sb) {
            const uint64_t sum = ma + mb;
            if (sum < ma) {  // carry out
                const uint64_t new_rem = (sum << 63) | (rem_b >> 1) | (rem_b & 1ull);
                return round_and_pack(sa, ea + 1, 0x8000000000000000ull | (sum >> 1), new_rem, prec, rnd);
            }
            return round_and_pack(sa, ea, sum, rem_b, prec, rnd);
        } else {
            const uint64_t borrow = (rem_b != 0) ? 1ull : 0ull;
            const uint64_t diff_m = ma - mb - borrow;
            const uint64_t diff_rem = 0ull - rem_b;
            return round_and_pack(sa, ea, diff_m, diff_rem, prec, rnd);
        }
    }

    static inline Float80 sub(Float80 a, Float80 b, uint32_t fpcr = 0) {
        return add(a, fneg(b), fpcr);
    }

    static inline Float80 mul(Float80 a, Float80 b, uint32_t fpcr = 0) {
        if (a.is_nan() || b.is_nan()) return qnan();
        const bool neg = a.sign() != b.sign();
        if (a.is_inf() || b.is_inf()) {
            if (a.is_zero() || b.is_zero()) return qnan();
            return inf(neg);
        }
        if (a.is_zero() || b.is_zero()) return zero(neg);

        int32_t ea = a.exp() == 0 ? 1 : a.exp();
        int32_t eb = b.exp() == 0 ? 1 : b.exp();
        uint64_t ma = a.mant;
        uint64_t mb = b.mant;
        if ((ma & 0x8000000000000000ull) == 0) {
            const int lz = __builtin_clzll(ma);
            ma <<= lz;
            ea -= lz;
        }
        if ((mb & 0x8000000000000000ull) == 0) {
            const int lz = __builtin_clzll(mb);
            mb <<= lz;
            eb -= lz;
        }

        __extension__ using u128 = unsigned __int128;
        const u128 prod = static_cast<u128>(ma) * static_cast<u128>(mb);
        uint64_t hi = static_cast<uint64_t>(prod >> 64);
        uint64_t lo = static_cast<uint64_t>(prod);
        int32_t e = ea + eb - kExpBias;
        if ((hi & 0x8000000000000000ull) != 0) {
            ++e;
        } else {
            hi = (hi << 1) | (lo >> 63);
            lo <<= 1;
        }
        return round_and_pack(neg, e, hi, lo, fpcr_prec(fpcr), fpcr_rnd(fpcr));
    }

    static inline Float80 div(Float80 a, Float80 b, uint32_t fpcr = 0) {
        if (a.is_nan() || b.is_nan()) return qnan();
        const bool neg = a.sign() != b.sign();
        if (a.is_inf()) {
            if (b.is_inf()) return qnan();
            return inf(neg);
        }
        if (b.is_inf()) return zero(neg);
        if (b.is_zero()) {
            if (a.is_zero()) return qnan();
            return inf(neg);
        }
        if (a.is_zero()) return zero(neg);

        int32_t ea = a.exp() == 0 ? 1 : a.exp();
        int32_t eb = b.exp() == 0 ? 1 : b.exp();
        uint64_t ma = a.mant;
        uint64_t mb = b.mant;
        if ((ma & 0x8000000000000000ull) == 0) {
            const int lz = __builtin_clzll(ma);
            ma <<= lz;
            ea -= lz;
        }
        if ((mb & 0x8000000000000000ull) == 0) {
            const int lz = __builtin_clzll(mb);
            mb <<= lz;
            eb -= lz;
        }

        int32_t e = ea - eb + kExpBias;
        if (ma < mb) {
            --e;
        }
        __extension__ using u128 = unsigned __int128;
        u128 rem = ma;
        if (ma >= mb) {
            // first bit is 1 at bit 63
        } else {
            rem <<= 1;
        }
        uint64_t q = 0;
        for (int i = 63; i >= 0; --i) {
            if (rem >= mb) {
                rem -= mb;
                q |= (1ull << i);
            }
            rem <<= 1;
        }
        // Extra guard + sticky bits
        uint64_t rem_bits = 0;
        if (rem >= mb) {
            rem -= mb;
            rem_bits |= 0x8000000000000000ull;
        }
        if (rem != 0) {
            rem_bits |= 1ull;
        }
        return round_and_pack(neg, e, q, rem_bits, fpcr_prec(fpcr), fpcr_rnd(fpcr));
    }

    static inline Float80 sqrt(Float80 a, uint32_t fpcr = 0) {
        if (a.is_nan()) return qnan();
        if (a.is_zero()) return a;
        if (a.sign()) return qnan();
        if (a.is_inf()) return a;

        int32_t ea = a.exp() == 0 ? 1 : a.exp();
        uint64_t ma = a.mant;
        if ((ma & 0x8000000000000000ull) == 0) {
            const int lz = __builtin_clzll(ma);
            ma <<= lz;
            ea -= lz;
        }
        int32_t exp_unbiased = ea - kExpBias;
        __extension__ using u128 = unsigned __int128;
        u128 rad = static_cast<u128>(ma) << 63;  // 127-bit aligned (even exp -> bit 126 = 1)
        if ((exp_unbiased & 1) != 0) {
            rad <<= 1;
            --exp_unbiased;
        }
        const int32_t res_exp = (exp_unbiased >> 1) + kExpBias;

        // Integer sqrt of 128-bit rad -> 64-bit q + guard
        u128 root = 0;
        u128 rem = 0;
        for (int i = 63; i >= 0; --i) {
            rem = (rem << 2) | ((rad >> (i * 2)) & 3u);
            const u128 trial = (root << 2) | 1u;
            root <<= 1;
            if (rem >= trial) {
                rem -= trial;
                root |= 1u;
            }
        }
        // One extra step for guard bit
        rem <<= 2;
        const u128 trial = (root << 2) | 1u;
        uint64_t rem_bits = 0;
        if (rem >= trial) {
            rem -= trial;
            rem_bits |= 0x8000000000000000ull;
        }
        if (rem != 0) {
            rem_bits |= 1ull;
        }
        return round_and_pack(false, res_exp, static_cast<uint64_t>(root), rem_bits,
                              fpcr_prec(fpcr), fpcr_rnd(fpcr));
    }

    static inline int cmp(Float80 a, Float80 b) {
        // Returns -1 (a < b), 0 (a == b), +1 (a > b), 2 (unordered/NaN)
        if (a.is_nan() || b.is_nan()) return 2;
        if (a.is_zero() && b.is_zero()) return 0;
        if (a.sign() != b.sign()) return a.sign() ? -1 : 1;
        if (a.exp() != b.exp()) {
            const bool lt = a.exp() < b.exp();
            return (lt ^ a.sign()) ? -1 : 1;
        }
        if (a.mant != b.mant) {
            const bool lt = a.mant < b.mant;
            return (lt ^ a.sign()) ? -1 : 1;
        }
        return 0;
    }

    static inline Float80 fscale(Float80 dst, Float80 scale, uint32_t fpcr = 0) {
        if (dst.is_nan() || scale.is_nan()) return qnan();
        if (scale.is_inf()) return qnan();
        if (dst.is_zero() || dst.is_inf()) return dst;
        const int64_t s = scale.to_int64(0x10u);  // RZ
        int32_t e = static_cast<int32_t>(dst.exp()) + static_cast<int32_t>(std::clamp<int64_t>(s, -65536, 65536));
        return round_and_pack(dst.sign(), e, dst.mant, 0, fpcr_prec(fpcr), fpcr_rnd(fpcr));
    }

    static inline Float80 fmod_or_rem(Float80 a, Float80 b, bool is_rem, uint8_t& out_qbyte, uint32_t fpcr = 0) {
        out_qbyte = 0;
        if (a.is_nan() || b.is_nan() || a.is_inf() || b.is_zero()) return qnan();
        if (b.is_inf() || a.is_zero()) return a;
        const Float80 qf = div(a, b, 0);
        const Float80 qi = fint(qf, is_rem ? 0 : 1);  // RN for FREM, RZ for FMOD
        const int64_t q = qi.to_int64(0x10u);
        out_qbyte = static_cast<uint8_t>(((q < 0) ? 0x80u : 0u) | (static_cast<uint64_t>(q < 0 ? -q : q) & 0x7Fu));
        return sub(a, mul(qi, b, 0), fpcr);
    }

    static constexpr Float80 rom_constant(uint8_t rom_off) {
        switch (rom_off) {
            case 0x00: return make(false, 0x4000, 0xC90FDAA22168C235ull);  // pi
            case 0x0B: return make(false, 0x3FFD, 0x9A209A84FBCFF799ull);  // log10(2)
            case 0x0C: return make(false, 0x4000, 0xADF85458A2BB4A9Bull);  // e
            case 0x0D: return make(false, 0x3FFF, 0xB8AA3B295C17F0BCull);  // log2(e)
            case 0x0E: return make(false, 0x3FFD, 0xDE5BD8A937287195ull);  // log10(e)
            case 0x0F: return zero(false);                                 // 0.0
            case 0x30: return make(false, 0x3FFE, 0xB17217F7D1CF79ACull);  // ln(2)
            case 0x31: return make(false, 0x4000, 0x935D8DDDAAA8AC17ull);  // ln(10)
            case 0x32: return make(false, 0x3FFF, 0x8000000000000000ull);  // 10^0
            case 0x33: return make(false, 0x4002, 0xA000000000000000ull);  // 10^1
            case 0x34: return make(false, 0x4005, 0xC800000000000000ull);  // 10^2
            case 0x35: return make(false, 0x400C, 0x9C40000000000000ull);  // 10^4
            case 0x36: return make(false, 0x4019, 0xBEBC200000000000ull);  // 10^8
            case 0x37: return make(false, 0x4034, 0x8E1BC9BF04000000ull);  // 10^16
            case 0x38: return make(false, 0x4069, 0x9DC5ADA82B70B59Eull);  // 10^32
            case 0x39: return make(false, 0x40D3, 0xC2781F49FFCFA6D5ull);  // 10^64
            case 0x3A: return make(false, 0x41A8, 0x93BA47C980E98CE0ull);  // 10^128
            case 0x3B: return make(false, 0x4351, 0xAA7EEBFB9DF9DE8Eull);  // 10^256
            case 0x3C: return make(false, 0x46A3, 0xE319A0AEA60E91C7ull);  // 10^512
            case 0x3D: return make(false, 0x4D48, 0xC976758681750C17ull);  // 10^1024
            case 0x3E: return make(false, 0x5A92, 0x9E8B3B5DC53D5DE5ull);  // 10^2048
            case 0x3F: return make(false, 0x7525, 0xC46052028A20979Bull);  // 10^4096
            default:   return zero(false);
        }
    }

    static inline Float80 exp(Float80 x, uint32_t fpcr = 0) {
        if (x.is_nan()) return qnan();
        if (x.is_inf()) return x.sign() ? zero() : inf();
        if (x.is_zero()) return rom_constant(0x32);
        if (x.exp() > kExpBias + 14) return x.sign() ? zero() : inf();
        // Range reduction: x = k * ln(2) + r, |r| <= ln(2)/2
        const Float80 ln2 = rom_constant(0x30);
        const Float80 inv_ln2 = rom_constant(0x0D);
        const Float80 kf = fint(mul(x, inv_ln2, 0), 0);
        const int64_t k = kf.to_int64(0);
        const Float80 r = sub(x, mul(kf, ln2, 0), 0);
        Float80 sum = rom_constant(0x32);
        Float80 term = rom_constant(0x32);
        for (int n = 1; n <= 28; ++n) {
            term = div(mul(term, r, 0), from_int32(n), 0);
            const Float80 next = add(sum, term, 0);
            if (term.exp() + 68 < sum.exp()) {
                sum = next;
                break;
            }
            sum = next;
        }
        return round_and_pack(sum.sign(), static_cast<int32_t>(sum.exp()) + static_cast<int32_t>(k),
                              sum.mant, 0, fpcr_prec(fpcr), fpcr_rnd(fpcr));
    }

    static inline Float80 exp2(Float80 x, uint32_t fpcr = 0) {
        return exp(mul(x, rom_constant(0x30), 0), fpcr);
    }

    static inline Float80 exp10(Float80 x, uint32_t fpcr = 0) {
        return exp(mul(x, rom_constant(0x31), 0), fpcr);
    }

    static inline Float80 expm1(Float80 x, uint32_t fpcr = 0) {
        if (x.is_finite() && !x.is_zero() && x.exp() < kExpBias - 1) {
            // Small x: direct Taylor x + x^2/2! + ... avoids cancellation
            Float80 sum = x;
            Float80 term = x;
            for (int n = 2; n <= 28; ++n) {
                term = div(mul(term, x, 0), from_int32(n), 0);
                sum = add(sum, term, 0);
                if (term.exp() + 68 < sum.exp()) break;
            }
            return sum.rounded(fpcr_prec(fpcr), fpcr_rnd(fpcr));
        }
        return sub(exp(x, 0), rom_constant(0x32), fpcr);
    }

    static inline Float80 log(Float80 x, uint32_t fpcr = 0) {
        if (x.is_nan()) return qnan();
        if (x.is_zero()) return inf(true);
        if (x.sign()) return qnan();
        if (x.is_inf()) return inf(false);
        // x = m * 2^e with m in [1/sqrt(2), sqrt(2)]
        int32_t e = static_cast<int32_t>(x.exp()) - kExpBias;
        Float80 m = make(false, kExpBias, x.mant);
        const Float80 sqrt2 = make(false, kExpBias, 0xB504F333F9DE6484ull);
        if (cmp(m, sqrt2) > 0) {
            m = make(false, kExpBias - 1, m.mant);
            ++e;
        }
        // y = (m - 1) / (m + 1), ln(m) = 2 * (y + y^3/3 + y^5/5 + ...)
        const Float80 one = rom_constant(0x32);
        const Float80 y = div(sub(m, one, 0), add(m, one, 0), 0);
        const Float80 y2 = mul(y, y, 0);
        Float80 sum = y;
        Float80 p = y;
        for (int n = 3; n <= 45; n += 2) {
            p = mul(p, y2, 0);
            const Float80 term = div(p, from_int32(n), 0);
            sum = add(sum, term, 0);
            if (term.exp() + 68 < sum.exp()) break;
        }
        const Float80 lnm = mul(sum, from_int32(2), 0);
        return add(lnm, mul(from_int64(e), rom_constant(0x30), 0), fpcr);
    }

    static inline Float80 log10(Float80 x, uint32_t fpcr = 0) {
        return mul(log(x, 0), rom_constant(0x0E), fpcr);
    }

    static inline Float80 log2(Float80 x, uint32_t fpcr = 0) {
        return mul(log(x, 0), rom_constant(0x0D), fpcr);
    }

    static inline Float80 log1p(Float80 x, uint32_t fpcr = 0) {
        if (x.is_finite() && !x.is_zero() && x.exp() < kExpBias - 1) {
            // y = x / (x + 2), ln(1 + x) = 2 * (y + y^3/3 + y^5/5 + ...)
            const Float80 y = div(x, add(x, from_int32(2), 0), 0);
            const Float80 y2 = mul(y, y, 0);
            Float80 sum = y;
            Float80 p = y;
            for (int n = 3; n <= 45; n += 2) {
                p = mul(p, y2, 0);
                const Float80 term = div(p, from_int32(n), 0);
                sum = add(sum, term, 0);
                if (term.exp() + 68 < sum.exp()) break;
            }
            return mul(sum, from_int32(2), fpcr);
        }
        return log(add(rom_constant(0x32), x, 0), fpcr);
    }

    static inline void sincos(Float80 x, Float80& out_sin, Float80& out_cos, uint32_t fpcr = 0) {
        if (!x.is_finite()) {
            out_sin = qnan();
            out_cos = qnan();
            return;
        }
        if (x.is_zero()) {
            out_sin = x;
            out_cos = rom_constant(0x32);
            return;
        }
        // Range reduction: x = k * (pi/2) + r, |r| <= pi/4
        const Float80 pi = rom_constant(0x00);
        const Float80 half_pi = make(false, pi.exp() - 1, pi.mant);
        const Float80 kf = fint(div(x, half_pi, 0), 0);
        const int64_t q = kf.to_int64(0);
        const Float80 r = sub(x, mul(kf, half_pi, 0), 0);

        const Float80 r2 = mul(r, r, 0);
        Float80 s_sum = r;
        Float80 s_term = r;
        for (int n = 2; n <= 24; n += 2) {
            s_term = fneg(div(mul(s_term, r2, 0), from_int32(n * (n + 1)), 0));
            s_sum = add(s_sum, s_term, 0);
            if (s_term.exp() + 68 < s_sum.exp()) break;
        }
        Float80 c_sum = rom_constant(0x32);
        Float80 c_term = rom_constant(0x32);
        for (int n = 1; n <= 24; n += 2) {
            c_term = fneg(div(mul(c_term, r2, 0), from_int32(n * (n + 1)), 0));
            c_sum = add(c_sum, c_term, 0);
            if (c_term.exp() + 68 < c_sum.exp()) break;
        }

        switch (q & 3) {
            case 0: out_sin = s_sum; out_cos = c_sum; break;
            case 1: out_sin = c_sum; out_cos = fneg(s_sum); break;
            case 2: out_sin = fneg(s_sum); out_cos = fneg(c_sum); break;
            case 3: out_sin = fneg(c_sum); out_cos = s_sum; break;
        }
        const int prec = fpcr_prec(fpcr);
        const int rnd = fpcr_rnd(fpcr);
        out_sin = out_sin.rounded(prec, rnd);
        out_cos = out_cos.rounded(prec, rnd);
    }

    static inline Float80 sin(Float80 x, uint32_t fpcr = 0) {
        Float80 s, c;
        sincos(x, s, c, fpcr);
        return s;
    }

    static inline Float80 cos(Float80 x, uint32_t fpcr = 0) {
        Float80 s, c;
        sincos(x, s, c, fpcr);
        return c;
    }

    static inline Float80 tan(Float80 x, uint32_t fpcr = 0) {
        Float80 s, c;
        sincos(x, s, c, 0);
        return div(s, c, fpcr);
    }

    static inline Float80 sinh(Float80 x, uint32_t fpcr = 0) {
        if (!x.is_finite() || x.is_zero()) return x;
        const Float80 ep = expm1(x, 0);
        const Float80 em = expm1(fneg(x), 0);
        return mul(sub(ep, em, 0), make(false, kExpBias - 1, 0x8000000000000000ull), fpcr);
    }

    static inline Float80 cosh(Float80 x, uint32_t fpcr = 0) {
        if (x.is_nan()) return qnan();
        if (x.is_inf()) return inf();
        const Float80 ep = exp(x, 0);
        const Float80 em = exp(fneg(x), 0);
        return mul(add(ep, em, 0), make(false, kExpBias - 1, 0x8000000000000000ull), fpcr);
    }

    static inline Float80 tanh(Float80 x, uint32_t fpcr = 0) {
        if (x.is_nan()) return qnan();
        if (x.is_inf()) return make(x.sign(), kExpBias, 0x8000000000000000ull);
        if (x.is_zero()) return x;
        return div(sinh(x, 0), cosh(x, 0), fpcr);
    }

    static inline Float80 atanh(Float80 x, uint32_t fpcr = 0) {
        const Float80 one = rom_constant(0x32);
        return mul(log(div(add(one, x, 0), sub(one, x, 0), 0), 0),
                   make(false, kExpBias - 1, 0x8000000000000000ull), fpcr);
    }
};

}  // namespace amiga
