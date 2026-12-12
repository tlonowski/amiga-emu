#include "amiga/m68k.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <utility>

namespace amiga {

namespace {

constexpr uint32_t size_mask(Size s) {
  switch (s) {
  case Size::Byte:
    return 0x000000FFu;
  case Size::Word:
    return 0x0000FFFFu;
  case Size::Long:
    return 0xFFFFFFFFu;
  }
  return 0xFFFFFFFFu;
}

constexpr uint32_t size_sign_bit(Size s) {
  switch (s) {
  case Size::Byte:
    return 0x00000080u;
  case Size::Word:
    return 0x00008000u;
  case Size::Long:
    return 0x80000000u;
  }
  return 0x80000000u;
}

constexpr uint32_t sign_extend_to_32(uint32_t val, Size s) {
  switch (s) {
  case Size::Byte:
    return static_cast<uint32_t>(
        static_cast<int32_t>(static_cast<int8_t>(val)));
  case Size::Word:
    return static_cast<uint32_t>(
        static_cast<int32_t>(static_cast<int16_t>(val)));
  case Size::Long:
    return val;
  }
  return val;
}

constexpr uint32_t addr_increment(uint8_t reg, Size s) {
  if (s == Size::Byte && reg == 7) {
    return 2; // A7 stays word-aligned on byte stack operations.
  }
  return static_cast<uint32_t>(s);
}

constexpr Size decode_size_00_01_10(uint8_t bits) {
  switch (bits & 0x3u) {
  case 0:
    return Size::Byte;
  case 1:
    return Size::Word;
  default:
    return Size::Long;
  }
}

uint32_t read_sized(Bus &bus, uint32_t addr, Size s) {
  switch (s) {
  case Size::Byte:
    return bus.read8(addr);
  case Size::Word:
    return bus.read16(addr);
  case Size::Long:
    return bus.read32(addr);
  }
  return 0;
}

void write_sized(Bus &bus, uint32_t addr, Size s, uint32_t val) {
  switch (s) {
  case Size::Byte:
    bus.write8(addr, static_cast<uint8_t>(val));
    break;
  case Size::Word:
    bus.write16(addr, static_cast<uint16_t>(val));
    break;
  case Size::Long:
    bus.write32(addr, val);
    break;
  }
}

} // namespace

M68k::M68k(Bus &bus) : bus_(bus) {}

void M68k::reset() {
  d_.fill(0);
  a_.fill(0);
  vbr_ = 0;
  cacr_ = 0;
  caar_ = 0;
  sfc_ = 0;
  dfc_ = 0;
  mmu_tc_ = 0;
  mmu_crp_ = 0;
  mmu_srp_ = 0;
  mmu_tt0_ = 0;
  mmu_tt1_ = 0;
  mmu_sr_ = 0;
  invalidate_icache();
  invalidate_dcache();
  icache_hits_in_step_ = 0;
  dcache_hits_in_step_ = 0;
  fp_.fill(0.0);
  fpcr_ = 0;
  fpsr_ = 0;
  fpiar_ = 0;
  fpu_initialized_ = false;
  usp_ = 0;
  ssp_ = 0;
  sr_ = 0x2700;
  halted_ = false;
  pending_ipl_ = 0;
  total_cycles_ = 0;

  ssp_ = bus_.read32(0x000000u);
  a_[7] = ssp_;
  pc_ = bus_.read32(0x000004u);
  flush_prefetch();
}

void M68k::set_sr(uint16_t new_sr) {
  new_sr &= SR_MASK;
  const bool was_sup = is_supervisor();
  const bool now_sup = (new_sr & FLAG_S) != 0;
  if (was_sup != now_sup) {
    if (was_sup) {
      ssp_ = a_[7];
      a_[7] = usp_;
    } else {
      usp_ = a_[7];
      a_[7] = ssp_;
    }
  }
  sr_ = new_sr;
}

void M68k::set_usp(uint32_t val) {
  if (is_supervisor()) {
    usp_ = val;
  } else {
    a_[7] = val;
  }
}

void M68k::set_ssp(uint32_t val) {
  if (is_supervisor()) {
    a_[7] = val;
  } else {
    ssp_ = val;
  }
}

void M68k::invalidate_icache() {
  for (auto &entry : icache_) {
    entry.valid = false;
  }
}

void M68k::invalidate_icache_entry(uint32_t addr) {
  const size_t idx = (addr >> 2) & 0x3Fu;
  icache_[idx].valid = false;
}

uint16_t M68k::icache_read16(uint32_t logical_addr) {
  bool mmu_ci = false;
  const uint32_t addr = (is_32bit() && (mmu_tc_ & 0x80000000u) != 0u)
                            ? translate_mmu_addr(logical_addr, false, mmu_ci)
                            : logical_addr;
  if (!is_020() || (cacr_ & 0x0001u) == 0u || mmu_ci) {
    return bus_.read16(addr);
  }
  const uint32_t eff = is_32bit() ? addr : (addr & 0x00FFFFFFu);
  const size_t idx = (eff >> 2) & 0x3Fu;
  const uint32_t tag = eff >> 8;
  ICacheEntry &entry = icache_[idx];
  if (entry.valid && entry.tag == tag) {
    ++icache_hits_in_step_;
    return static_cast<uint16_t>((eff & 2u) ? (entry.data & 0xFFFFu)
                                            : (entry.data >> 16));
  }
  if ((cacr_ & 0x0002u) != 0u) { // Freeze cache: miss does not allocate
    return bus_.read16(eff);
  }
  if (is_32bit() &&
      (cacr_ & 0x0010u) != 0u) { // IBE: 16-byte instruction burst fill
    const uint32_t base16 = eff & ~0xFu;
    for (uint32_t k = 0; k < 4u; ++k) {
      const uint32_t a = base16 + k * 4u;
      ICacheEntry &e = icache_[(a >> 2) & 0x3Fu];
      e.tag = a >> 8;
      e.data = bus_.read32(a);
      e.valid = true;
    }
    return static_cast<uint16_t>((eff & 2u) ? (entry.data & 0xFFFFu)
                                            : (entry.data >> 16));
  }
  const uint32_t word32 = bus_.read32(eff & ~3u);
  entry.tag = tag;
  entry.data = word32;
  entry.valid = true;
  return static_cast<uint16_t>((eff & 2u) ? (word32 & 0xFFFFu)
                                          : (word32 >> 16));
}

void M68k::invalidate_dcache() {
  for (auto &entry : dcache_) {
    entry.valid = false;
  }
}

void M68k::invalidate_dcache_entry(uint32_t addr) {
  const size_t idx = (addr >> 2) & 0x3Fu;
  dcache_[idx].valid = false;
}

uint32_t M68k::translate_mmu_addr(uint32_t logical_addr, bool is_write,
                                  bool &out_cache_inhibit, uint16_t *out_mmusr,
                                  uint32_t *out_desc_addr) const {
  out_cache_inhibit = false;
  if (!is_32bit()) {
    return logical_addr;
  }

  auto match_tt = [&](uint32_t tt) -> bool {
    if ((tt & 0x00008000u) == 0u)
      return false; // E bit
    const uint32_t base = (tt >> 24) & 0xFFu;
    const uint32_t mask = (tt >> 16) & 0xFFu;
    const uint32_t top8 = (logical_addr >> 24) & 0xFFu;
    if ((top8 & ~mask) != (base & ~mask))
      return false;
    const bool rw_mask = (tt & 0x00000100u) != 0u; // RWM == 1 ignores R/W
    if (!rw_mask) {
      const bool want_read = (tt & 0x00000200u) != 0u;
      if (is_write == want_read)
        return false;
    }
    return true;
  };

  if (match_tt(mmu_tt0_)) {
    out_cache_inhibit = (mmu_tt0_ & 0x00000400u) != 0u;
    if (out_mmusr)
      *out_mmusr =
          static_cast<uint16_t>(0x0040u | (out_cache_inhibit ? 0x0020u : 0u));
    if (out_desc_addr)
      *out_desc_addr = logical_addr;
    return logical_addr;
  }
  if (match_tt(mmu_tt1_)) {
    out_cache_inhibit = (mmu_tt1_ & 0x00000400u) != 0u;
    if (out_mmusr)
      *out_mmusr =
          static_cast<uint16_t>(0x0040u | (out_cache_inhibit ? 0x0020u : 0u));
    if (out_desc_addr)
      *out_desc_addr = logical_addr;
    return logical_addr;
  }

  if ((mmu_tc_ & 0x80000000u) == 0u) {
    if (out_mmusr)
      *out_mmusr = 0u;
    if (out_desc_addr)
      *out_desc_addr = logical_addr;
    return logical_addr;
  }

  const uint64_t root =
      (is_supervisor() && (mmu_tc_ & 0x02000000u) != 0u) ? mmu_srp_ : mmu_crp_;
  uint32_t desc_hi = static_cast<uint32_t>(root >> 32);
  uint32_t table_addr = static_cast<uint32_t>(root) & 0xFFFFFFF0u;
  uint8_t dt = static_cast<uint8_t>(desc_hi & 0x3u);
  if (dt < 2u) {
    if (out_mmusr)
      *out_mmusr = 0x0400u; // Invalid
    return logical_addr;
  }

  uint32_t shift = (mmu_tc_ >> 16) & 0xFu; // IS (Initial Shift)
  uint16_t levels = 0;
  uint32_t last_desc_addr = table_addr;

  if ((mmu_tc_ & 0x01000000u) != 0u) { // FCL
    const uint32_t fc = is_supervisor() ? 5u : 1u;
    last_desc_addr = table_addr + fc * ((dt == 3u) ? 8u : 4u);
    const uint32_t d0 = bus_.read32(last_desc_addr);
    const uint32_t d1 = (dt == 3u) ? bus_.read32(last_desc_addr + 4u) : d0;
    dt = static_cast<uint8_t>(d0 & 0x3u);
    if (dt < 2u) {
      if (out_mmusr)
        *out_mmusr = 0x0400u;
      if (out_desc_addr)
        *out_desc_addr = last_desc_addr;
      return logical_addr;
    }
    table_addr = d1 & 0xFFFFFFF0u;
  }

  for (int lvl = 0; lvl < 4; ++lvl) {
    const uint32_t ti = (mmu_tc_ >> (12 - lvl * 4)) & 0xFu;
    if (ti == 0u)
      break;
    if (shift + ti > 32u)
      break;
    const uint32_t idx = (logical_addr << shift) >> (32u - ti);
    shift += ti;
    ++levels;

    last_desc_addr = table_addr + idx * ((dt == 3u) ? 8u : 4u);
    const uint32_t d0 = bus_.read32(last_desc_addr);
    const uint32_t d1 = (dt == 3u) ? bus_.read32(last_desc_addr + 4u) : d0;
    const uint8_t next_dt = static_cast<uint8_t>(d0 & 0x3u);
    const bool wp = (d0 & 0x00000004u) != 0u;
    const bool ci = (d0 & 0x00000040u) != 0u;

    if (next_dt == 0u) {
      if (out_mmusr)
        *out_mmusr = static_cast<uint16_t>(0x0400u | (levels & 7u));
      if (out_desc_addr)
        *out_desc_addr = last_desc_addr;
      return logical_addr;
    }
    if (next_dt == 1u) { // Page descriptor (leaf or early termination)
      out_cache_inhibit = ci;
      const uint32_t page_bits = (shift < 32u) ? (32u - shift) : 0u;
      const uint32_t page_mask =
          (page_bits >= 32u) ? 0xFFFFFFFFu : ((1u << page_bits) - 1u);
      const uint32_t phys = (d1 & ~page_mask) | (logical_addr & page_mask);
      if (out_mmusr) {
        uint16_t sr = static_cast<uint16_t>(levels & 7u);
        if (ci)
          sr |= 0x0020u;
        if (wp)
          sr |= 0x0008u;
        if ((d0 & 0x00000010u) != 0u)
          sr |= 0x0010u; // M (Modified)
        *out_mmusr = sr;
      }
      if (out_desc_addr)
        *out_desc_addr = last_desc_addr;
      return phys;
    }
    dt = next_dt;
    table_addr = d1 & 0xFFFFFFF0u;
  }

  if (out_mmusr)
    *out_mmusr = static_cast<uint16_t>(levels & 7u);
  if (out_desc_addr)
    *out_desc_addr = last_desc_addr;
  return logical_addr;
}

uint32_t M68k::dcache_read(uint32_t logical_addr, Size s) {
  bool mmu_ci = false;
  const uint32_t addr =
      (is_32bit() && ((mmu_tc_ & 0x80000000u) != 0u ||
                      ((mmu_tt0_ | mmu_tt1_) & 0x8000u) != 0u))
          ? translate_mmu_addr(logical_addr, false, mmu_ci)
          : logical_addr;
  if (!is_32bit() || (cacr_ & 0x0100u) == 0u || mmu_ci ||
      !bus_.is_data_cacheable(addr)) {
    return read_sized(bus_, addr, s);
  }
  const uint32_t byte_off = addr & 3u;
  const uint32_t nbytes = static_cast<uint32_t>(s);
  if (byte_off + nbytes > 4u) {
    uint32_t res = 0;
    for (uint32_t i = 0; i < nbytes; ++i) {
      res = (res << 8) | (dcache_read(logical_addr + i, Size::Byte) & 0xFFu);
    }
    return res;
  }

  const size_t idx = (addr >> 2) & 0x3Fu;
  const uint32_t tag = addr >> 8;
  ICacheEntry &entry = dcache_[idx];
  uint32_t word32 = 0;

  if (entry.valid && entry.tag == tag) {
    ++dcache_hits_in_step_;
    word32 = entry.data;
  } else if ((cacr_ & 0x0200u) != 0u) { // FD (Freeze Data Cache)
    return read_sized(bus_, addr, s);
  } else if ((cacr_ & 0x1000u) !=
             0u) { // DBE: 16-byte (4-longword) data burst fill
    const uint32_t base16 = addr & ~0xFu;
    for (uint32_t k = 0; k < 4u; ++k) {
      const uint32_t a = base16 + k * 4u;
      ICacheEntry &e = dcache_[(a >> 2) & 0x3Fu];
      e.tag = a >> 8;
      e.data = bus_.read32(a);
      e.valid = true;
    }
    word32 = entry.data;
  } else {
    word32 = bus_.read32(addr & ~3u);
    entry.tag = tag;
    entry.data = word32;
    entry.valid = true;
  }

  switch (s) {
  case Size::Byte:
    return (word32 >> ((3u - byte_off) * 8u)) & 0xFFu;
  case Size::Word:
    return (word32 >> ((2u - byte_off) * 8u)) & 0xFFFFu;
  case Size::Long:
    return word32;
  }
  return word32;
}

void M68k::dcache_write(uint32_t logical_addr, Size s, uint32_t val) {
  bool mmu_ci = false;
  const uint32_t addr =
      (is_32bit() && ((mmu_tc_ & 0x80000000u) != 0u ||
                      ((mmu_tt0_ | mmu_tt1_) & 0x8000u) != 0u))
          ? translate_mmu_addr(logical_addr, true, mmu_ci)
          : logical_addr;
  // 68030 D-Cache is always write-through to the external bus
  write_sized(bus_, addr, s, val);
  if (is_020() && (cacr_ & 0x0001u) != 0u) {
    const uint32_t eff = is_32bit() ? addr : (addr & 0x00FFFFFFu);
    const uint32_t nbytes = static_cast<uint32_t>(s);
    for (uint32_t b = 0; b < nbytes; ++b) {
      const uint32_t a = eff + b;
      ICacheEntry &ie = icache_[(a >> 2) & 0x3Fu];
      if (ie.valid && ie.tag == (a >> 8)) {
        ie.valid = false;
      }
    }
  }
  if (!is_32bit() || (cacr_ & 0x0100u) == 0u || mmu_ci ||
      !bus_.is_data_cacheable(addr)) {
    return;
  }
  const uint32_t byte_off = addr & 3u;
  const uint32_t nbytes = static_cast<uint32_t>(s);
  if (byte_off + nbytes > 4u) {
    invalidate_dcache_entry(addr);
    invalidate_dcache_entry(addr + nbytes - 1u);
    return;
  }

  const size_t idx = (addr >> 2) & 0x3Fu;
  const uint32_t tag = addr >> 8;
  ICacheEntry &entry = dcache_[idx];
  const bool hit = entry.valid && entry.tag == tag;
  const bool wa = (cacr_ & 0x2000u) != 0u; // WA (Write Allocate)
  const bool fd = (cacr_ & 0x0200u) != 0u; // FD (Freeze Data Cache)

  if (hit) {
    if (s == Size::Long) {
      entry.data = val;
    } else if (s == Size::Word) {
      const uint32_t shift = (2u - byte_off) * 8u;
      entry.data =
          (entry.data & ~(0xFFFFu << shift)) | ((val & 0xFFFFu) << shift);
    } else {
      const uint32_t shift = (3u - byte_off) * 8u;
      entry.data = (entry.data & ~(0xFFu << shift)) | ((val & 0xFFu) << shift);
    }
  } else if (wa && !fd) {
    entry.tag = tag;
    entry.data = (s == Size::Long) ? val : bus_.read32(addr & ~3u);
    entry.valid = true;
  }
}

uint16_t M68k::fetch16() {
  if (!is_020() && prefetch_count_ >= 1 && prefetch_pc_ == pc_) {
    const uint16_t val = prefetch_q0_;
    pc_ += 2;
    prefetch_pc_ = pc_;
    if (prefetch_count_ == 2) {
      prefetch_q0_ = prefetch_q1_;
      prefetch_q1_ = icache_read16(pc_ + 2u);
    } else {
      prefetch_q0_ = icache_read16(pc_);
      prefetch_count_ = 1;
    }
    return val;
  }
  const uint16_t val = icache_read16(pc_);
  pc_ += 2;
  return val;
}

uint32_t M68k::fetch32() {
  const uint32_t hi = icache_read16(pc_);
  const uint32_t lo = icache_read16(pc_ + 2u);
  pc_ += 4;
  return (hi << 16) | lo;
}

void M68k::push16(uint16_t val) {
  a_[7] -= 2;
  dcache_write(a_[7], Size::Word, val);
}

void M68k::push32(uint32_t val) {
  a_[7] -= 4;
  dcache_write(a_[7], Size::Long, val);
}

uint16_t M68k::pop16() {
  const uint16_t val = static_cast<uint16_t>(dcache_read(a_[7], Size::Word));
  a_[7] += 2;
  return val;
}

uint32_t M68k::pop32() {
  const uint32_t val = dcache_read(a_[7], Size::Long);
  a_[7] += 4;
  return val;
}

void M68k::raise_exception(uint8_t vector) {
  exception_taken_ = true;
  if (vector == 4 || vector == 8 || vector == 10 || vector == 11) {
    pc_ = instr_pc_;
  }
  const uint16_t old_sr = sr_;
  set_sr(static_cast<uint16_t>((sr_ | FLAG_S) & ~FLAG_T));
  if (is_020()) {
    push16(static_cast<uint16_t>(vector) * 4u); // Format $0 + vector offset
  }
  push32(pc_);
  push16(old_sr);
  pc_ = bus_.read32(vbr_ + static_cast<uint32_t>(vector) * 4u);
  flush_prefetch();
  total_cycles_ += 34;
}

M68k::ResolvedEA M68k::resolve_indexed_ea(uint32_t base_addr,
                                          bool /*base_is_pc*/) {
  ResolvedEA ea{};
  ea.kind = ResolvedEA::Kind::Memory;
  const uint16_t ext = fetch16();
  const uint8_t xreg = (ext >> 12) & 0x7u;
  const uint32_t raw_x = (ext & 0x8000u) ? a_[xreg] : d_[xreg];
  const int32_t x_val =
      (ext & 0x0800u)
          ? static_cast<int32_t>(raw_x)
          : static_cast<int32_t>(static_cast<int16_t>(raw_x & 0xFFFFu));
  const uint32_t scale = is_020() ? ((ext >> 9) & 0x3u) : 0u;
  const int64_t x_scaled = static_cast<int64_t>(x_val) << scale;

  if (!is_020() || (ext & 0x0100u) == 0) {
    const auto disp = static_cast<int8_t>(ext & 0xFFu);
    ea.addr = static_cast<uint32_t>(static_cast<int64_t>(base_addr) + disp +
                                    x_scaled);
    ea.cycles = 10;
    return ea;
  }

  const bool bs = (ext & 0x0080u) != 0;
  const bool is = (ext & 0x0040u) != 0;
  const uint8_t bd_size = (ext >> 4) & 0x3u;
  const uint8_t iis = ext & 0x7u;

  int32_t bd = 0;
  if (bd_size == 2)
    bd = static_cast<int32_t>(static_cast<int16_t>(fetch16()));
  else if (bd_size == 3)
    bd = static_cast<int32_t>(fetch32());

  const uint32_t base = bs ? 0u : base_addr;
  const int64_t idx = is ? 0 : x_scaled;

  if (iis == 0) {
    ea.addr = static_cast<uint32_t>(static_cast<int64_t>(base) + bd + idx);
    ea.cycles = 12;
    return ea;
  }

  const uint8_t od_size = iis & 0x3u;
  int32_t od = 0;
  if (od_size == 2)
    od = static_cast<int32_t>(static_cast<int16_t>(fetch16()));
  else if (od_size == 3)
    od = static_cast<int32_t>(fetch32());

  const bool post = (iis & 0x4u) != 0;
  const uint32_t ptr_addr =
      post ? static_cast<uint32_t>(static_cast<int64_t>(base) + bd)
           : static_cast<uint32_t>(static_cast<int64_t>(base) + bd + idx);
  const uint32_t ptr = dcache_read(ptr_addr, Size::Long);
  ea.addr = post ? static_cast<uint32_t>(static_cast<int64_t>(ptr) + idx + od)
                 : static_cast<uint32_t>(static_cast<int64_t>(ptr) + od);
  ea.cycles = 18;
  return ea;
}

M68k::ResolvedEA M68k::resolve_ea(uint8_t mode, uint8_t reg, Size size) {
  ResolvedEA ea{};
  const uint32_t word_penalty = (size == Size::Long) ? 4u : 0u;

  switch (mode & 0x7u) {
  case 0: // Dn
    ea.kind = ResolvedEA::Kind::DataReg;
    ea.reg = reg;
    return ea;
  case 1: // An
    ea.kind = ResolvedEA::Kind::AddrReg;
    ea.reg = reg;
    return ea;
  case 2: // (An)
    ea.kind = ResolvedEA::Kind::Memory;
    ea.addr = a_[reg];
    ea.cycles = 4 + word_penalty;
    return ea;
  case 3: // (An)+
    ea.kind = ResolvedEA::Kind::Memory;
    ea.addr = a_[reg];
    a_[reg] += addr_increment(reg, size);
    ea.cycles = 4 + word_penalty;
    return ea;
  case 4: // -(An)
    a_[reg] -= addr_increment(reg, size);
    ea.kind = ResolvedEA::Kind::Memory;
    ea.addr = a_[reg];
    ea.cycles = 6 + word_penalty;
    return ea;
  case 5: { // (d16, An)
    const auto disp = static_cast<int16_t>(fetch16());
    ea.kind = ResolvedEA::Kind::Memory;
    ea.addr = static_cast<uint32_t>(static_cast<int32_t>(a_[reg]) + disp);
    ea.cycles = 8 + word_penalty;
    return ea;
  }
  case 6: { // (d8, An, Xn) / 68020 full ext
    ResolvedEA res = resolve_indexed_ea(a_[reg], false);
    res.cycles += word_penalty;
    return res;
  }
  case 7:
    switch (reg & 0x7u) {
    case 0: // (xxx).W
      ea.kind = ResolvedEA::Kind::Memory;
      ea.addr = static_cast<uint32_t>(
          static_cast<int32_t>(static_cast<int16_t>(fetch16())));
      ea.cycles = 8 + word_penalty;
      return ea;
    case 1: // (xxx).L
      ea.kind = ResolvedEA::Kind::Memory;
      ea.addr = fetch32();
      ea.cycles = 12 + word_penalty;
      return ea;
    case 2: { // (d16, PC)
      const uint32_t base = pc_;
      const auto disp = static_cast<int16_t>(fetch16());
      ea.kind = ResolvedEA::Kind::Memory;
      ea.addr = static_cast<uint32_t>(static_cast<int32_t>(base) + disp);
      ea.cycles = 8 + word_penalty;
      return ea;
    }
    case 3: { // (d8, PC, Xn) / 68020 full ext
      const uint32_t base = pc_;
      ResolvedEA res = resolve_indexed_ea(base, true);
      res.cycles += word_penalty;
      return res;
    }
    case 4: // #imm
      ea.kind = ResolvedEA::Kind::Immediate;
      if (size == Size::Long) {
        ea.imm = fetch32();
        ea.cycles = 8;
      } else {
        ea.imm = fetch16() & size_mask(size);
        ea.cycles = 4;
      }
      return ea;
    default:
      break;
    }
    break;
  }
  return ea;
}

uint32_t M68k::read_ea(const ResolvedEA &ea, Size size) {
  const uint32_t mask = size_mask(size);
  switch (ea.kind) {
  case ResolvedEA::Kind::DataReg:
    return d_[ea.reg] & mask;
  case ResolvedEA::Kind::AddrReg:
    return a_[ea.reg] & mask;
  case ResolvedEA::Kind::Memory:
    return dcache_read(ea.addr, size) & mask;
  case ResolvedEA::Kind::Immediate:
    return ea.imm & mask;
  }
  return 0;
}

void M68k::write_ea(const ResolvedEA &ea, Size size, uint32_t val) {
  const uint32_t mask = size_mask(size);
  switch (ea.kind) {
  case ResolvedEA::Kind::DataReg:
    d_[ea.reg] = (d_[ea.reg] & ~mask) | (val & mask);
    break;
  case ResolvedEA::Kind::AddrReg:
    a_[ea.reg] =
        (size == Size::Word) ? sign_extend_to_32(val, Size::Word) : val;
    break;
  case ResolvedEA::Kind::Memory:
    dcache_write(ea.addr, size, val & mask);
    break;
  case ResolvedEA::Kind::Immediate:
    break;
  }
}

uint32_t M68k::read_modify_write_ea(uint8_t mode, uint8_t reg, Size size,
                                    ResolvedEA &out_ea) {
  out_ea = resolve_ea(mode, reg, size);
  return read_ea(out_ea, size);
}

void M68k::set_ccr(uint8_t ccr) {
  sr_ = static_cast<uint16_t>((sr_ & 0xFFE0u) | (ccr & 0x1Fu));
}

void M68k::update_nz_flags(uint32_t result, Size size, bool clear_vc) {
  const uint32_t masked = result & size_mask(size);
  uint16_t clear_mask = FLAG_Z | FLAG_N;
  if (clear_vc) {
    clear_mask |= FLAG_V | FLAG_C;
  }
  sr_ &= static_cast<uint16_t>(~clear_mask);
  if (masked == 0) {
    sr_ |= FLAG_Z;
  }
  if ((masked & size_sign_bit(size)) != 0) {
    sr_ |= FLAG_N;
  }
}

uint32_t M68k::add_with_flags(uint32_t dst, uint32_t src, Size size,
                              bool with_x, bool set_x) {
  const uint32_t mask = size_mask(size);
  const uint32_t sbit = size_sign_bit(size);
  const uint32_t d = dst & mask;
  const uint32_t s = src & mask;
  const uint32_t x = (with_x && (sr_ & FLAG_X)) ? 1u : 0u;

  const uint64_t sum = static_cast<uint64_t>(d) + static_cast<uint64_t>(s) + x;
  const uint32_t res = static_cast<uint32_t>(sum) & mask;

  const bool carry = sum > mask;
  const bool overflow = ((~(d ^ s)) & (d ^ res) & sbit) != 0;

  uint16_t clear_mask =
      FLAG_C | FLAG_V | FLAG_Z | FLAG_N | (set_x ? FLAG_X : 0u);
  sr_ &= static_cast<uint16_t>(~clear_mask);
  if (carry) {
    sr_ |= FLAG_C;
    if (set_x)
      sr_ |= FLAG_X;
  }
  if (overflow)
    sr_ |= FLAG_V;
  if (res == 0) {
    // Note: for ADDX, Z is only cleared when non-zero; for regular ADD it's set
    // when zero.
    if (!with_x)
      sr_ |= FLAG_Z;
  }
  if ((res & sbit) != 0)
    sr_ |= FLAG_N;

  return res;
}

uint32_t M68k::sub_with_flags(uint32_t dst, uint32_t src, Size size,
                              bool with_x, bool set_x) {
  const uint32_t mask = size_mask(size);
  const uint32_t sbit = size_sign_bit(size);
  const uint32_t d = dst & mask;
  const uint32_t s = src & mask;
  const uint32_t x = (with_x && (sr_ & FLAG_X)) ? 1u : 0u;

  const uint64_t diff = static_cast<uint64_t>(d) - static_cast<uint64_t>(s) - x;
  const uint32_t res = static_cast<uint32_t>(diff) & mask;

  const bool borrow = static_cast<uint64_t>(d) < (static_cast<uint64_t>(s) + x);
  const bool overflow = ((d ^ s) & (d ^ res) & sbit) != 0;

  uint16_t clear_mask =
      FLAG_C | FLAG_V | FLAG_Z | FLAG_N | (set_x ? FLAG_X : 0u);
  sr_ &= static_cast<uint16_t>(~clear_mask);
  if (borrow) {
    sr_ |= FLAG_C;
    if (set_x)
      sr_ |= FLAG_X;
  }
  if (overflow)
    sr_ |= FLAG_V;
  if (res == 0) {
    if (!with_x)
      sr_ |= FLAG_Z;
  }
  if ((res & sbit) != 0)
    sr_ |= FLAG_N;

  return res;
}

bool M68k::test_condition(uint8_t cc) const {
  const bool c = (sr_ & FLAG_C) != 0;
  const bool v = (sr_ & FLAG_V) != 0;
  const bool z = (sr_ & FLAG_Z) != 0;
  const bool n = (sr_ & FLAG_N) != 0;

  switch (cc & 0xFu) {
  case 0x0:
    return true; // T
  case 0x1:
    return false; // F
  case 0x2:
    return !c && !z; // HI
  case 0x3:
    return c || z; // LS
  case 0x4:
    return !c; // CC / HS
  case 0x5:
    return c; // CS / LO
  case 0x6:
    return !z; // NE
  case 0x7:
    return z; // EQ
  case 0x8:
    return !v; // VC
  case 0x9:
    return v; // VS
  case 0xA:
    return !n; // PL
  case 0xB:
    return n; // MI
  case 0xC:
    return n == v; // GE
  case 0xD:
    return n != v; // LT
  case 0xE:
    return !z && (n == v); // GT
  case 0xF:
    return z || (n != v); // LE
  }
  return false;
}

uint32_t M68k::step() {
  const uint8_t cur_ipl = static_cast<uint8_t>((sr_ >> 8) & 0x7u);
  if (pending_ipl_ != 0 && (pending_ipl_ == 7 || pending_ipl_ > cur_ipl)) {
    halted_ = false;
    const uint8_t level = pending_ipl_;
    if (level == 7) {
      pending_ipl_ = 0; // NMI is edge-triggered
    }
    const uint16_t old_sr = sr_;
    const uint16_t new_sr =
        static_cast<uint16_t>(((sr_ | FLAG_S) & ~FLAG_T & ~FLAG_IPL_MASK) |
                              (static_cast<uint16_t>(level) << 8));
    set_sr(new_sr);
    if (is_020()) {
      push16(static_cast<uint16_t>((24u + level) * 4u));
    }
    push32(pc_);
    push16(old_sr);
    pc_ = bus_.read32(vbr_ + static_cast<uint32_t>(24u + level) * 4u);
    flush_prefetch();
    total_cycles_ += 44;
    return 44;
  }

  if (halted_) {
    total_cycles_ += 4;
    return 4;
  }

  instr_pc_ = pc_;
  const bool trace = (sr_ & FLAG_T) != 0;
  exception_taken_ = false;
  icache_hits_in_step_ = 0;
  dcache_hits_in_step_ = 0;
  (void)bus_.take_wait_cycles();
  uint16_t op = 0;
  if (!is_020()) {
    if (prefetch_count_ == 0 || prefetch_pc_ != pc_) {
      prefetch_pc_ = pc_;
      prefetch_q0_ = icache_read16(pc_);
      prefetch_q1_ = icache_read16(pc_ + 2u);
      prefetch_count_ = 2;
    } else if (prefetch_count_ == 1) {
      prefetch_q1_ = icache_read16(pc_ + 2u);
      prefetch_count_ = 2;
    }
    op = prefetch_q0_;
    pc_ += 2u;
    prefetch_pc_ = pc_;
    prefetch_q0_ = prefetch_q1_;
    prefetch_count_ = 1;
  } else {
    op = fetch16();
  }
  uint32_t cycles = execute_opcode(op);
  if (!is_020() && !halted_ && !exception_taken_) {
    if (prefetch_count_ == 1 && prefetch_pc_ == pc_) {
      prefetch_q1_ = icache_read16(pc_ + 2u);
      prefetch_count_ = 2;
    } else if (prefetch_pc_ != pc_) {
      flush_prefetch();
    }
  }
  const uint32_t total_cache_hits = icache_hits_in_step_ + dcache_hits_in_step_;
  if (total_cache_hits > 0 && cycles > 2u) {
    const uint32_t saved = std::min(cycles - 2u, total_cache_hits * 2u);
    cycles -= saved;
  }
  const uint32_t bus_wait = bus_.take_wait_cycles();
  if (bus_wait > 0u) {
    const uint32_t mult = is_32bit() ? 3u : (is_020() ? 2u : 1u);
    cycles += bus_wait * mult;
  }
  total_cycles_ += cycles;
  if (trace && !exception_taken_ && !halted_) {
    raise_exception(9);
    return cycles + 34;
  }
  return cycles;
}

uint32_t M68k::execute_opcode(uint16_t op) {
  const uint8_t group = (op >> 12) & 0xFu;
  switch (group) {
  case 0x0:
    return exec_group0(op);
  case 0x1:
    return exec_move(op, Size::Byte);
  case 0x2:
    return exec_move(op, Size::Long);
  case 0x3:
    return exec_move(op, Size::Word);
  case 0x4:
    return exec_group4(op);
  case 0x5:
    return exec_group5(op);
  case 0x6:
    return exec_group6(op);
  case 0x7: { // MOVEQ
    if ((op & 0x0100u) == 0) {
      const uint8_t reg = (op >> 9) & 0x7u;
      const uint32_t val = sign_extend_to_32(op & 0xFFu, Size::Byte);
      d_[reg] = val;
      update_nz_flags(val, Size::Long);
      return 4;
    }
    break;
  }
  case 0x8:
    return exec_group8(op);
  case 0x9:
    return exec_group9_or_d(op, false);
  case 0xA:
    raise_exception(10);
    return 34;
  case 0xB:
    return exec_group_b(op);
  case 0xC:
    return exec_group_c(op);
  case 0xD:
    return exec_group9_or_d(op, true);
  case 0xE:
    return exec_group_e(op);
  case 0xF:
    if (is_32bit() && (op & 0xFFC0u) == 0xF000u) {
      return exec_mmu(op);
    }
    if (is_32bit() && (op & 0x0E00u) == 0x0200u) {
      return exec_fpu(op);
    }
    raise_exception(11);
    return 34;
  default:
    break;
  }

  raise_exception(4); // Illegal instruction
  return 34;
}

uint32_t M68k::exec_bit_op(uint8_t bit_op, uint8_t bit_num, uint8_t ea_mode,
                           uint8_t ea_reg, uint32_t extra_cycles) {
  const bool is_reg = (ea_mode == 0);
  const Size size = is_reg ? Size::Long : Size::Byte;
  const uint32_t bit = 1u << (bit_num & (is_reg ? 31u : 7u));

  ResolvedEA ea{};
  const uint32_t val = read_modify_write_ea(ea_mode, ea_reg, size, ea);
  if ((val & bit) == 0) {
    sr_ |= FLAG_Z;
  } else {
    sr_ &= static_cast<uint16_t>(~FLAG_Z);
  }

  uint32_t res = val;
  uint32_t base_cycles = 8;
  switch (bit_op & 0x3u) {
  case 0:
    return (is_reg ? 6u : 4u) + extra_cycles + ea.cycles; // BTST
  case 1:
    res = val ^ bit;
    break; // BCHG
  case 2:
    res = val & ~bit;
    if (is_reg)
      base_cycles = 10;
    break; // BCLR
  case 3:
    res = val | bit;
    break; // BSET
  }
  write_ea(ea, size, res);
  return base_cycles + extra_cycles + ea.cycles;
}

uint32_t M68k::exec_group0(uint16_t op) {
  const uint8_t ea_mode = (op >> 3) & 0x7u;
  const uint8_t ea_reg = op & 0x7u;
  const uint8_t size_bits = (op >> 6) & 0x3u;

  // MOVEP Dn, (d16, An) / (d16, An), Dn
  if ((op & 0x0138u) == 0x0108u) {
    const uint8_t dn = (op >> 9) & 0x7u;
    const auto disp = static_cast<int16_t>(fetch16());
    uint32_t addr =
        static_cast<uint32_t>(static_cast<int32_t>(a_[ea_reg]) + disp);
    const bool is_long = (op & 0x0040u) != 0;
    const bool to_mem = (op & 0x0080u) != 0;
    const int count = is_long ? 4 : 2;
    if (to_mem) {
      for (int i = count - 1; i >= 0; --i) {
        dcache_write(addr, Size::Byte,
                     static_cast<uint8_t>((d_[dn] >> (i * 8)) & 0xFFu));
        addr += 2;
      }
    } else {
      uint32_t res = 0;
      for (int i = 0; i < count; ++i) {
        res = (res << 8) | (dcache_read(addr, Size::Byte) & 0xFFu);
        addr += 2;
      }
      const uint32_t mask = is_long ? 0xFFFFFFFFu : 0xFFFFu;
      d_[dn] = (d_[dn] & ~mask) | (res & mask);
    }
    return is_long ? 24 : 16;
  }

  // Dynamic bit operations: BTST/BCHG/BCLR/BSET Dn, <ea>
  if ((op & 0x0100u) != 0) {
    const uint8_t dn = (op >> 9) & 0x7u;
    return exec_bit_op(size_bits, static_cast<uint8_t>(d_[dn]), ea_mode, ea_reg,
                       0);
  }

  // Static bit operations: BTST/BCHG/BCLR/BSET #imm, <ea>
  if ((op & 0xFF00u) == 0x0800u) {
    const uint8_t bit_num = static_cast<uint8_t>(fetch16() & 0xFFu);
    return exec_bit_op(size_bits, bit_num, ea_mode, ea_reg, 4);
  }

  // MOVES (68010/020/030): 0000 1110 ss mmm rrr (size_bits < 3)
  if ((op & 0xFF00u) == 0x0E00u && size_bits < 3 && is_020()) {
    if (!is_supervisor()) {
      raise_exception(8); // Privilege violation
      return 34;
    }
    const uint16_t ext = fetch16();
    const Size size = decode_size_00_01_10(size_bits);
    const bool is_addr = (ext & 0x8000u) != 0;
    const uint8_t reg = static_cast<uint8_t>((ext >> 12) & 0x7u);
    const bool to_ea = (ext & 0x0800u) != 0;
    const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, size);
    if (to_ea) {
      const uint32_t val = is_addr ? a_[reg] : d_[reg];
      write_ea(ea, size, val);
    } else {
      uint32_t val = read_ea(ea, size);
      if (is_addr) {
        if (size == Size::Word) {
          val = static_cast<uint32_t>(
              static_cast<int32_t>(static_cast<int16_t>(val & 0xFFFFu)));
        }
        a_[reg] = val;
      } else {
        const uint32_t mask = size_mask(size);
        d_[reg] = (d_[reg] & ~mask) | (val & mask);
      }
    }
    return 18 + ea.cycles;
  }

  // Immediate ALU operations: ORI (0000), ANDI (0200), SUBI (0400), ADDI
  // (0600), EORI (0A00), CMPI (0C00)
  if (size_bits < 3) {
    const Size size = decode_size_00_01_10(size_bits);
    const uint8_t subop = (op >> 9) & 0x7u;

    // Special forms to CCR / SR (ea_mode == 7, ea_reg == 4)
    if (ea_mode == 7 && ea_reg == 4 &&
        (subop == 0 || subop == 1 || subop == 5)) {
      const uint16_t imm = fetch16();
      if (size == Size::Word && !is_supervisor()) {
        raise_exception(8); // Privilege violation
        return 34;
      }
      const uint16_t cur = sr_;
      uint16_t next = cur;
      if (subop == 0)
        next = cur | imm;
      else if (subop == 1)
        next = cur & imm;
      else
        next = cur ^ imm;

      if (size == Size::Byte) {
        set_ccr(static_cast<uint8_t>(next));
      } else {
        set_sr(next);
      }
      return 20;
    }

    const uint32_t imm =
        (size == Size::Long) ? fetch32() : (fetch16() & size_mask(size));
    ResolvedEA dst_ea{};
    const uint32_t dst = read_modify_write_ea(ea_mode, ea_reg, size, dst_ea);
    uint32_t res = dst;

    const uint32_t imm_base =
        (ea_mode == 0)
            ? ((size == Size::Long) ? (subop == 6 ? 14u : 16u) : 8u)
            : ((subop == 6) ? ((size == Size::Long) ? 12u : 8u)
                            : ((size == Size::Long) ? 20u : 12u));

    switch (subop) {
    case 0: // ORI
      res = dst | imm;
      update_nz_flags(res, size);
      write_ea(dst_ea, size, res);
      return imm_base + dst_ea.cycles;
    case 1: // ANDI
      res = dst & imm;
      update_nz_flags(res, size);
      write_ea(dst_ea, size, res);
      return imm_base + dst_ea.cycles;
    case 2: // SUBI
      res = sub_with_flags(dst, imm, size, false, true);
      write_ea(dst_ea, size, res);
      return imm_base + dst_ea.cycles;
    case 3: // ADDI
      res = add_with_flags(dst, imm, size, false, true);
      write_ea(dst_ea, size, res);
      return imm_base + dst_ea.cycles;
    case 5: // EORI
      res = dst ^ imm;
      update_nz_flags(res, size);
      write_ea(dst_ea, size, res);
      return imm_base + dst_ea.cycles;
    case 6: // CMPI
      (void)sub_with_flags(dst, imm, size, false, false);
      return imm_base + dst_ea.cycles;
    default:
      break;
    }
  }

  raise_exception(4);
  return 34;
}

uint32_t M68k::exec_move(uint16_t op, Size size) {
  const uint8_t src_mode = (op >> 3) & 0x7u;
  const uint8_t src_reg = op & 0x7u;
  const uint8_t dst_reg = (op >> 9) & 0x7u;
  const uint8_t dst_mode = (op >> 6) & 0x7u;

  const ResolvedEA src_ea = resolve_ea(src_mode, src_reg, size);
  const uint32_t val = read_ea(src_ea, size);

  const ResolvedEA dst_ea = resolve_ea(dst_mode, dst_reg, size);
  write_ea(dst_ea, size, val);

  // MOVEA does not alter CCR flags.
  if (dst_mode != 1) {
    update_nz_flags(val, size);
  }

  // Destination -(An) does not incur the 2-cycle source pre-decrement penalty.
  const uint32_t dst_cycles =
      (dst_mode == 4 && dst_ea.cycles >= 2u) ? (dst_ea.cycles - 2u) : dst_ea.cycles;
  return 4 + src_ea.cycles + dst_cycles;
}

uint32_t M68k::exec_group4(uint16_t op) {
  if (op == 0x4E71u) { // NOP
    return 4;
  }
  if (op == 0x4AFCu) { // ILLEGAL
    raise_exception(4);
    return 34;
  }
  if (op == 0x4E72u) { // STOP #imm
    if (!is_supervisor()) {
      raise_exception(8);
      return 34;
    }
    set_sr(fetch16());
    halted_ = true;
    return 4;
  }
  if (op == 0x4E75u) { // RTS
    pc_ = pop32();
    return 16;
  }
  if (op == 0x4E77u) { // RTR
    set_ccr(static_cast<uint8_t>(pop16()));
    pc_ = pop32();
    return 20;
  }
  if (op == 0x4E73u) { // RTE
    if (!is_supervisor()) {
      raise_exception(8);
      return 34;
    }
    const uint16_t new_sr = pop16();
    const uint32_t new_pc = pop32();
    if (is_020()) {
      const uint16_t fmt = pop16();
      if ((fmt >> 12) == 2u) {
        (void)pop32();
      }
    }
    set_sr(new_sr);
    pc_ = new_pc;
    return 20;
  }
  if (op == 0x4E74u && is_020()) { // RTD #disp16
    const auto disp = static_cast<int16_t>(fetch16());
    pc_ = pop32();
    a_[7] = static_cast<uint32_t>(static_cast<int32_t>(a_[7]) + disp);
    return 16;
  }
  if ((op == 0x4E7Au || op == 0x4E7Bu) && is_020()) { // MOVEC
    if (!is_supervisor()) {
      raise_exception(8);
      return 34;
    }
    const uint16_t ext = fetch16();
    const uint8_t rreg = (ext >> 12) & 0x7u;
    const bool is_addr = (ext & 0x8000u) != 0;
    const uint16_t ctrl = ext & 0x0FFFu;
    const bool to_ctrl = (op == 0x4E7Bu);
    uint32_t &gp = is_addr ? a_[rreg] : d_[rreg];

    auto access_ctrl = [&](uint32_t val,
                           bool write) -> std::pair<uint32_t, bool> {
      switch (ctrl) {
      case 0x000:
        if (write)
          sfc_ = val & 0x7u;
        return {sfc_, true};
      case 0x001:
        if (write)
          dfc_ = val & 0x7u;
        return {dfc_, true};
      case 0x002:
        if (write) {
          if ((val & 0x0008u) != 0u)
            invalidate_icache();
          if ((val & 0x0004u) != 0u)
            invalidate_icache_entry(caar_);
          if (is_32bit() && (val & 0x0800u) != 0u)
            invalidate_dcache();
          if (is_32bit() && (val & 0x0400u) != 0u)
            invalidate_dcache_entry(caar_);
          cacr_ = val & (is_32bit() ? 0x3313u : 0x0003u);
        }
        return {cacr_, true};
      case 0x800:
        if (write)
          usp_ = val;
        return {usp_, true};
      case 0x801:
        if (write)
          vbr_ = val;
        return {vbr_, true};
      case 0x802:
        if (write)
          caar_ = val & 0xFFFFFFFCu;
        return {caar_, true};
      case 0x803:
      case 0x804:
        return {a_[7], true}; // MSP/ISP
      case 0x003:
      case 0x004:
      case 0x005:
      case 0x006:
      case 0x007:
      case 0x805:
      case 0x806:
      case 0x807:
        return {0, is_32bit()}; // 68030/040 MMU stubs
      default:
        return {0, false};
      }
    };
    if (to_ctrl) {
      if (!access_ctrl(gp, true).second) {
        raise_exception(4);
        return 34;
      }
    } else {
      const auto [v, ok] = access_ctrl(0, false);
      if (!ok) {
        raise_exception(4);
        return 34;
      }
      gp = v;
    }
    return 12;
  }
  if (op == 0x4E70u) { // RESET
    if (!is_supervisor()) {
      raise_exception(8);
      return 34;
    }
    bus_.reset_peripherals();
    return 132;
  }
  if ((op & 0xFFF0u) == 0x4E40u) { // TRAP #vector
    const uint8_t vec = 32u + (op & 0xFu);
    raise_exception(vec);
    return 34;
  }
  if ((op & 0xFFF8u) == 0x4E50u) { // LINK An, #disp16
    const uint8_t reg = op & 0x7u;
    const auto disp = static_cast<int16_t>(fetch16());
    push32(a_[reg]);
    a_[reg] = a_[7];
    a_[7] = static_cast<uint32_t>(static_cast<int32_t>(a_[7]) + disp);
    return 16;
  }
  if ((op & 0xFFF8u) == 0x4E58u) { // UNLK An
    const uint8_t reg = op & 0x7u;
    a_[7] = a_[reg];
    a_[reg] = pop32();
    return 12;
  }
  if ((op & 0xFFF0u) == 0x4E60u) { // MOVE USP
    if (!is_supervisor()) {
      raise_exception(8);
      return 34;
    }
    const uint8_t reg = op & 0x7u;
    if ((op & 0x0008u) == 0) {
      usp_ = a_[reg];
    } else {
      a_[reg] = usp_;
    }
    return 4;
  }

  const uint8_t ea_mode = (op >> 3) & 0x7u;
  const uint8_t ea_reg = op & 0x7u;

  // EXTB.L Dn (68020) — must precede LEA since 0x49C0..0x49C7 matches (op &
  // 0x01C0) == 0x01C0 with ea_mode == 0
  if ((op & 0xFFF8u) == 0x49C0u && is_020()) {
    const uint8_t reg = op & 0x7u;
    d_[reg] = sign_extend_to_32(d_[reg] & 0xFFu, Size::Byte);
    update_nz_flags(d_[reg], Size::Long);
    return 4;
  }

  // LEA <ea>, An (control addressing modes only)
  if ((op & 0x01C0u) == 0x01C0u &&
      (ea_mode == 2 || ea_mode == 5 || ea_mode == 6 ||
       (ea_mode == 7 && ea_reg <= 3))) {
    const uint8_t reg = (op >> 9) & 0x7u;
    const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Long);
    a_[reg] = ea.addr;
    return ea.cycles;
  }

  // CHK.W <ea>, Dn
  if ((op & 0x01C0u) == 0x0180u) {
    const uint8_t reg = (op >> 9) & 0x7u;
    const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Word);
    const int16_t bound = static_cast<int16_t>(read_ea(ea, Size::Word));
    const int16_t val = static_cast<int16_t>(d_[reg] & 0xFFFFu);
    if (val < 0) {
      sr_ |= FLAG_N;
      raise_exception(6);
      return 40 + ea.cycles;
    }
    if (val > bound) {
      sr_ &= static_cast<uint16_t>(~FLAG_N);
      raise_exception(6);
      return 40 + ea.cycles;
    }
    return 10 + ea.cycles;
  }

  // MOVE from SR (0x40C0)
  if ((op & 0xFFC0u) == 0x40C0u) {
    const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Word);
    write_ea(ea, Size::Word, sr_);
    return 6 + ea.cycles;
  }

  // MOVE from CCR (0x42C0, 68010/020)
  if ((op & 0xFFC0u) == 0x42C0u && is_020()) {
    const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Word);
    write_ea(ea, Size::Word, sr_ & 0x001Fu);
    return 6 + ea.cycles;
  }

  // MOVE to CCR (0x44C0)
  if ((op & 0xFFC0u) == 0x44C0u) {
    const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Word);
    set_ccr(static_cast<uint8_t>(read_ea(ea, Size::Word)));
    return 12 + ea.cycles;
  }

  // MOVE to SR (0x46C0)
  if ((op & 0xFFC0u) == 0x46C0u) {
    if (!is_supervisor()) {
      raise_exception(8);
      return 34;
    }
    const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Word);
    set_sr(static_cast<uint16_t>(read_ea(ea, Size::Word)));
    return 12 + ea.cycles;
  }

  // PEA <ea>
  if ((op & 0xFFC0u) == 0x4840u && ea_mode != 0) {
    const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Long);
    push32(ea.addr);
    return 8 + ea.cycles;
  }

  // SWAP Dn
  if ((op & 0xFFF8u) == 0x4840u) {
    const uint8_t reg = op & 0x7u;
    d_[reg] = (d_[reg] >> 16) | (d_[reg] << 16);
    update_nz_flags(d_[reg], Size::Long);
    return 4;
  }

  // LINK.L An, #disp32 (68020)
  if ((op & 0xFFF8u) == 0x4808u && is_020()) {
    const uint8_t reg = op & 0x7u;
    const auto disp = static_cast<int32_t>(fetch32());
    push32(a_[reg]);
    a_[reg] = a_[7];
    a_[7] = static_cast<uint32_t>(static_cast<int32_t>(a_[7]) + disp);
    return 20;
  }

  // MULS.L / MULU.L (0x4C00..0x4C3F, 68020)
  if ((op & 0xFFC0u) == 0x4C00u && is_020()) {
    const uint16_t ext = fetch16();
    const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Long);
    const uint32_t src = read_ea(ea, Size::Long);
    const uint8_t dl = (ext >> 12) & 0x7u;
    const uint8_t dh = ext & 0x7u;
    const bool is_signed = (ext & 0x0800u) != 0;
    const bool is_64 = (ext & 0x0400u) != 0;

    sr_ &= static_cast<uint16_t>(~(FLAG_C | FLAG_V | FLAG_Z | FLAG_N));
    if (is_signed) {
      const int64_t res = static_cast<int64_t>(static_cast<int32_t>(src)) *
                          static_cast<int64_t>(static_cast<int32_t>(d_[dl]));
      d_[dl] = static_cast<uint32_t>(res);
      if (is_64) {
        d_[dh] = static_cast<uint32_t>(static_cast<uint64_t>(res) >> 32);
        if (res == 0)
          sr_ |= FLAG_Z;
        if (res < 0)
          sr_ |= FLAG_N;
      } else {
        update_nz_flags(d_[dl], Size::Long, false);
        if (res != static_cast<int64_t>(static_cast<int32_t>(d_[dl])))
          sr_ |= FLAG_V;
      }
    } else {
      const uint64_t res =
          static_cast<uint64_t>(src) * static_cast<uint64_t>(d_[dl]);
      d_[dl] = static_cast<uint32_t>(res);
      if (is_64) {
        d_[dh] = static_cast<uint32_t>(res >> 32);
        if (res == 0)
          sr_ |= FLAG_Z;
        if ((res >> 63) != 0)
          sr_ |= FLAG_N;
      } else {
        update_nz_flags(d_[dl], Size::Long, false);
        if ((res >> 32) != 0)
          sr_ |= FLAG_V;
      }
    }
    return 28 + ea.cycles;
  }

  // DIVS.L / DIVU.L / DIVSL.L / DIVUL.L (0x4C40..0x4C7F, 68020)
  if ((op & 0xFFC0u) == 0x4C40u && is_020()) {
    const uint16_t ext = fetch16();
    const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Long);
    const uint32_t src = read_ea(ea, Size::Long);
    if (src == 0) {
      raise_exception(5);
      return 40 + ea.cycles;
    }
    const uint8_t dq = (ext >> 12) & 0x7u;
    const uint8_t dr = ext & 0x7u;
    const bool is_signed = (ext & 0x0800u) != 0;
    const bool is_64 = (ext & 0x0400u) != 0;

    sr_ &= static_cast<uint16_t>(~(FLAG_C | FLAG_V));
    bool overflow = false;
    uint32_t quot = 0;
    uint32_t rem = 0;
    if (is_signed) {
      const int64_t dividend =
          is_64 ? static_cast<int64_t>((static_cast<uint64_t>(d_[dr]) << 32) |
                                       d_[dq])
                : static_cast<int64_t>(static_cast<int32_t>(d_[dq]));
      const int64_t divisor = static_cast<int32_t>(src);
      const int64_t q = dividend / divisor;
      const int64_t r = dividend % divisor;
      if (q < INT32_MIN || q > INT32_MAX) {
        overflow = true;
      } else {
        quot = static_cast<uint32_t>(static_cast<int32_t>(q));
        rem = static_cast<uint32_t>(static_cast<int32_t>(r));
      }
    } else {
      const uint64_t dividend =
          is_64 ? ((static_cast<uint64_t>(d_[dr]) << 32) | d_[dq])
                : static_cast<uint64_t>(d_[dq]);
      const uint64_t divisor = src;
      const uint64_t q = dividend / divisor;
      const uint64_t r = dividend % divisor;
      if (q > 0xFFFFFFFFull) {
        overflow = true;
      } else {
        quot = static_cast<uint32_t>(q);
        rem = static_cast<uint32_t>(r);
      }
    }
    if (overflow) {
      sr_ |= FLAG_V;
    } else {
      if (dr != dq || is_64) {
        d_[dr] = rem;
      }
      d_[dq] = quot;
      update_nz_flags(quot, Size::Long, false);
    }
    return 44 + ea.cycles;
  }

  // NBCD <ea>
  if ((op & 0xFFC0u) == 0x4800u) {
    ResolvedEA ea{};
    const uint8_t dst = static_cast<uint8_t>(
        read_modify_write_ea(ea_mode, ea_reg, Size::Byte, ea));
    const uint32_t res = exec_bcd_sub(0, dst);
    write_ea(ea, Size::Byte, res);
    return 6 + ea.cycles;
  }

  // EXT.W / EXT.L Dn
  if ((op & 0xFFB8u) == 0x4880u && ea_mode == 0) {
    const uint8_t reg = op & 0x7u;
    if ((op & 0x0040u) == 0) {
      const uint32_t res =
          sign_extend_to_32(d_[reg] & 0xFFu, Size::Byte) & 0xFFFFu;
      d_[reg] = (d_[reg] & 0xFFFF0000u) | res;
      update_nz_flags(res, Size::Word);
    } else {
      d_[reg] = sign_extend_to_32(d_[reg] & 0xFFFFu, Size::Word);
      update_nz_flags(d_[reg], Size::Long);
    }
    return 4;
  }

  // MOVEM
  if ((op & 0xFB80u) == 0x4880u) {
    const bool mem_to_reg = (op & 0x0400u) != 0;
    const Size size = ((op & 0x0040u) != 0) ? Size::Long : Size::Word;
    const uint32_t step_bytes = static_cast<uint32_t>(size);
    const uint16_t mask = fetch16();
    uint32_t cycles = mem_to_reg ? 12u : 8u;

    auto read_reg = [&](int idx) -> uint32_t {
      return (idx < 8) ? d_[idx] : a_[idx - 8];
    };
    auto write_reg = [&](int idx, uint32_t val) {
      if (idx < 8)
        d_[idx] = val;
      else
        a_[idx - 8] = val;
    };

    if (!mem_to_reg) {
      if (ea_mode == 4) { // -(An): mask bit 0 = A7, bit 15 = D0
        uint32_t addr = a_[ea_reg];
        for (int i = 0; i < 16; ++i) {
          if ((mask & (1u << i)) != 0) {
            addr -= step_bytes;
            dcache_write(addr, size, read_reg(15 - i));
            cycles += (size == Size::Long) ? 8 : 4;
          }
        }
        a_[ea_reg] = addr;
      } else {
        const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, size);
        uint32_t addr = ea.addr;
        for (int i = 0; i < 16; ++i) {
          if ((mask & (1u << i)) != 0) {
            dcache_write(addr, size, read_reg(i));
            addr += step_bytes;
            cycles += (size == Size::Long) ? 8 : 4;
          }
        }
        cycles += ea.cycles;
      }
    } else {
      uint32_t addr = 0;
      if (ea_mode == 3) { // (An)+
        addr = a_[ea_reg];
      } else {
        const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, size);
        addr = ea.addr;
        cycles += ea.cycles;
      }
      for (int i = 0; i < 16; ++i) {
        if ((mask & (1u << i)) != 0) {
          uint32_t val = dcache_read(addr, size);
          if (size == Size::Word) {
            val = sign_extend_to_32(val, Size::Word);
          }
          write_reg(i, val);
          addr += step_bytes;
          cycles += (size == Size::Long) ? 8 : 4;
        }
      }
      if (ea_mode == 3) {
        a_[ea_reg] = addr;
      }
    }
    return cycles;
  }

  // JSR / JMP
  if ((op & 0xFF80u) == 0x4E80u) {
    const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Long);
    if ((op & 0x0040u) == 0) {
      push32(pc_);
    }
    pc_ = ea.addr;
    return 8 + ea.cycles;
  }

  // TAS <ea>
  if ((op & 0xFFC0u) == 0x4AC0u) {
    ResolvedEA ea{};
    const uint8_t val = static_cast<uint8_t>(
        read_modify_write_ea(ea_mode, ea_reg, Size::Byte, ea));
    update_nz_flags(val, Size::Byte);
    write_ea(ea, Size::Byte, val | 0x80u);
    return 4 + ea.cycles;
  }

  // NEGX (0x4000), CLR (0x4200), NEG (0x4400), NOT (0x4600), TST (0x4A00)
  const uint8_t size_bits = (op >> 6) & 0x3u;
  if (size_bits < 3) {
    const Size size = decode_size_00_01_10(size_bits);
    const uint16_t prefix = op & 0xFF00u;
    if (prefix == 0x4000u) { // NEGX
      ResolvedEA ea{};
      const uint32_t dst = read_modify_write_ea(ea_mode, ea_reg, size, ea);
      const uint32_t res = sub_with_flags(0, dst, size, true, true);
      write_ea(ea, size, res);
      return 4 + ea.cycles;
    }
    if (prefix == 0x4200u) { // CLR
      ResolvedEA ea{};
      (void)read_modify_write_ea(ea_mode, ea_reg, size, ea);
      write_ea(ea, size, 0);
      update_nz_flags(0, size);
      return 4 + ea.cycles;
    }
    if (prefix == 0x4400u) { // NEG
      ResolvedEA ea{};
      const uint32_t dst = read_modify_write_ea(ea_mode, ea_reg, size, ea);
      const uint32_t res = sub_with_flags(0, dst, size, false, true);
      write_ea(ea, size, res);
      return 4 + ea.cycles;
    }
    if (prefix == 0x4600u) { // NOT
      ResolvedEA ea{};
      const uint32_t dst = read_modify_write_ea(ea_mode, ea_reg, size, ea);
      const uint32_t res = (~dst) & size_mask(size);
      write_ea(ea, size, res);
      update_nz_flags(res, size);
      return 4 + ea.cycles;
    }
    if (prefix == 0x4A00u) { // TST
      const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, size);
      const uint32_t val = read_ea(ea, size);
      update_nz_flags(val, size);
      return 4 + ea.cycles;
    }
  }

  raise_exception(4);
  return 34;
}

uint32_t M68k::exec_group5(uint16_t op) {
  const uint8_t ea_mode = (op >> 3) & 0x7u;
  const uint8_t ea_reg = op & 0x7u;
  const uint8_t size_bits = (op >> 6) & 0x3u;

  // DBcc Dn, <label>
  if (size_bits == 3 && ea_mode == 1) {
    const uint8_t cc = (op >> 8) & 0xFu;
    const uint32_t base = pc_;
    const auto disp = static_cast<int16_t>(fetch16());
    if (!test_condition(cc)) {
      const uint16_t count = static_cast<uint16_t>(d_[ea_reg] & 0xFFFFu) - 1u;
      d_[ea_reg] = (d_[ea_reg] & 0xFFFF0000u) | count;
      if (count != 0xFFFFu) {
        pc_ = static_cast<uint32_t>(static_cast<int32_t>(base) + disp);
        flush_prefetch();
        return 10;
      }
      return 14;
    }
    return 12;
  }

  // TRAPcc (68020)
  if (size_bits == 3 && ea_mode == 7 &&
      (ea_reg == 2 || ea_reg == 3 || ea_reg == 4) && is_020()) {
    const uint8_t cc = (op >> 8) & 0xFu;
    if (ea_reg == 2)
      (void)fetch16();
    else if (ea_reg == 3)
      (void)fetch32();
    if (test_condition(cc)) {
      raise_exception(7);
      return 34;
    }
    return 6;
  }

  // Scc <ea>
  if (size_bits == 3) {
    const uint8_t cc = (op >> 8) & 0xFu;
    const bool cond = test_condition(cc);
    const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Byte);
    write_ea(ea, Size::Byte, cond ? 0xFFu : 0x00u);
    if (ea_mode == 0) {
      return cond ? 6u : 4u;
    }
    return 8 + ea.cycles;
  }

  // ADDQ / SUBQ
  const Size size = decode_size_00_01_10(size_bits);
  uint32_t imm = (op >> 9) & 0x7u;
  if (imm == 0)
    imm = 8;
  const bool is_sub = (op & 0x0100u) != 0;

  if (ea_mode == 1) { // An: always 32-bit, no flags modified
    a_[ea_reg] = is_sub ? (a_[ea_reg] - imm) : (a_[ea_reg] + imm);
    return 8;
  }

  ResolvedEA ea{};
  const uint32_t dst = read_modify_write_ea(ea_mode, ea_reg, size, ea);
  const uint32_t res = is_sub ? sub_with_flags(dst, imm, size, false, true)
                              : add_with_flags(dst, imm, size, false, true);
  write_ea(ea, size, res);
  if (ea_mode == 0) {
    return (size == Size::Long) ? 8u : 4u;
  }
  return ((size == Size::Long) ? 12u : 8u) + ea.cycles;
}

uint32_t M68k::exec_group6(uint16_t op) {
  const uint8_t cc = (op >> 8) & 0xFu;
  const uint32_t base = pc_;
  int32_t disp = static_cast<int8_t>(op & 0xFFu);
  const bool is_ext_disp = (disp == 0) || (disp == -1 && is_020());
  if (disp == 0) {
    disp = static_cast<int16_t>(fetch16());
  } else if (disp == -1 && is_020()) {
    disp = static_cast<int32_t>(fetch32());
  }

  if (cc == 0x1) { // BSR
    push32(pc_);
    pc_ = static_cast<uint32_t>(static_cast<int32_t>(base) + disp);
    flush_prefetch();
    return 18;
  }

  if (test_condition(cc)) {
    pc_ = static_cast<uint32_t>(static_cast<int32_t>(base) + disp);
    flush_prefetch();
    return 10;
  }
  return is_ext_disp ? 12u : 8u;
}

uint32_t M68k::exec_bcd_add(uint8_t dst, uint8_t src) {
  const uint8_t x = (sr_ & FLAG_X) ? 1u : 0u;
  uint16_t lo = (dst & 0x0Fu) + (src & 0x0Fu) + x;
  uint16_t carry = 0;
  if (lo > 9u) {
    lo -= 10u;
    carry = 1u;
  }
  uint16_t hi = (dst >> 4) + (src >> 4) + carry;
  bool c_out = false;
  if (hi > 9u) {
    hi -= 10u;
    c_out = true;
  }
  const uint8_t res = static_cast<uint8_t>(((hi & 0x0Fu) << 4) | (lo & 0x0Fu));
  sr_ &= static_cast<uint16_t>(~(FLAG_C | FLAG_X));
  if (c_out) {
    sr_ |= FLAG_C | FLAG_X;
  }
  if (res != 0) {
    sr_ &= static_cast<uint16_t>(~FLAG_Z);
  }
  return res;
}

uint32_t M68k::exec_bcd_sub(uint8_t dst, uint8_t src) {
  const uint8_t x = (sr_ & FLAG_X) ? 1u : 0u;
  int16_t lo =
      static_cast<int16_t>(dst & 0x0Fu) - static_cast<int16_t>(src & 0x0Fu) - x;
  int16_t borrow = 0;
  if (lo < 0) {
    lo += 10;
    borrow = 1;
  }
  int16_t hi =
      static_cast<int16_t>(dst >> 4) - static_cast<int16_t>(src >> 4) - borrow;
  bool c_out = false;
  if (hi < 0) {
    hi += 10;
    c_out = true;
  }
  const uint8_t res = static_cast<uint8_t>(((hi & 0x0Fu) << 4) | (lo & 0x0Fu));
  sr_ &= static_cast<uint16_t>(~(FLAG_C | FLAG_X));
  if (c_out) {
    sr_ |= FLAG_C | FLAG_X;
  }
  if (res != 0) {
    sr_ &= static_cast<uint16_t>(~FLAG_Z);
  }
  return res;
}

uint32_t M68k::exec_group8(uint16_t op) {
  const uint8_t size_bits = (op >> 6) & 0x3u;
  const uint8_t reg = (op >> 9) & 0x7u;
  const uint8_t ea_mode = (op >> 3) & 0x7u;
  const uint8_t ea_reg = op & 0x7u;

  // SBCD
  if ((op & 0x01F0u) == 0x0100u) {
    if ((op & 0x0008u) == 0) {
      const uint8_t res = static_cast<uint8_t>(exec_bcd_sub(
          static_cast<uint8_t>(d_[reg]), static_cast<uint8_t>(d_[ea_reg])));
      d_[reg] = (d_[reg] & 0xFFFFFF00u) | res;
      return 6;
    }
    a_[ea_reg] -= addr_increment(ea_reg, Size::Byte);
    const uint8_t src =
        static_cast<uint8_t>(dcache_read(a_[ea_reg], Size::Byte));
    a_[reg] -= addr_increment(reg, Size::Byte);
    const uint8_t dst = static_cast<uint8_t>(dcache_read(a_[reg], Size::Byte));
    const uint8_t res = static_cast<uint8_t>(exec_bcd_sub(dst, src));
    dcache_write(a_[reg], Size::Byte, res);
    return 18;
  }

  // DIVU.W / DIVS.W
  if (size_bits == 3) {
    const bool is_signed = (op & 0x0100u) != 0;
    const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Word);
    const uint16_t divisor_u16 = static_cast<uint16_t>(read_ea(ea, Size::Word));
    if (divisor_u16 == 0) {
      raise_exception(5); // Zero Divide
      return 38 + ea.cycles;
    }

    sr_ &= static_cast<uint16_t>(~(FLAG_C | FLAG_V));
    if (!is_signed) {
      const uint32_t dividend = d_[reg];
      const uint32_t quotient = dividend / divisor_u16;
      const uint32_t rem = dividend % divisor_u16;
      if (quotient > 0xFFFFu) {
        sr_ |= FLAG_V;
      } else {
        d_[reg] = (rem << 16) | (quotient & 0xFFFFu);
        update_nz_flags(quotient, Size::Word);
      }
      return 140 + ea.cycles;
    }

    const int32_t dividend = static_cast<int32_t>(d_[reg]);
    const int16_t divisor = static_cast<int16_t>(divisor_u16);
    if (dividend == INT32_MIN && divisor == -1) {
      sr_ |= FLAG_V;
      return 158 + ea.cycles;
    }
    const int32_t quotient = dividend / divisor;
    const int32_t rem = dividend % divisor;
    if (quotient < -32768 || quotient > 32767) {
      sr_ |= FLAG_V;
    } else {
      d_[reg] = (static_cast<uint32_t>(static_cast<uint16_t>(rem)) << 16) |
                static_cast<uint16_t>(quotient);
      update_nz_flags(static_cast<uint32_t>(quotient), Size::Word);
    }
    return 158 + ea.cycles;
  }

  // OR
  const Size size = decode_size_00_01_10(size_bits);
  if ((op & 0x0100u) == 0) { // OR <ea>, Dn
    const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, size);
    const uint32_t res = (d_[reg] | read_ea(ea, size)) & size_mask(size);
    d_[reg] = (d_[reg] & ~size_mask(size)) | res;
    update_nz_flags(res, size);
    const uint32_t base =
        (size == Size::Long)
            ? ((ea_mode <= 1 || (ea_mode == 7 && ea_reg == 4)) ? 8u : 6u)
            : 4u;
    return base + ea.cycles;
  }
  ResolvedEA ea{};
  const uint32_t dst = read_modify_write_ea(ea_mode, ea_reg, size, ea);
  const uint32_t res = (dst | d_[reg]) & size_mask(size);
  write_ea(ea, size, res);
  update_nz_flags(res, size);
  return ((size == Size::Long) ? 12u : 8u) + ea.cycles;
}

uint32_t M68k::exec_group9_or_d(uint16_t op, bool is_add) {
  const uint8_t reg = (op >> 9) & 0x7u;
  const uint8_t opmode = (op >> 6) & 0x7u;
  const uint8_t ea_mode = (op >> 3) & 0x7u;
  const uint8_t ea_reg = op & 0x7u;

  // ADDA / SUBA
  if (opmode == 3 || opmode == 7) {
    const Size size = (opmode == 3) ? Size::Word : Size::Long;
    const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, size);
    const uint32_t src = sign_extend_to_32(read_ea(ea, size), size);
    a_[reg] = is_add ? (a_[reg] + src) : (a_[reg] - src);
    const uint32_t base =
        (size == Size::Word)
            ? 8u
            : ((ea_mode <= 1 || (ea_mode == 7 && ea_reg == 4)) ? 8u : 6u);
    return base + ea.cycles;
  }

  const Size size = decode_size_00_01_10(opmode & 0x3u);

  // ADDX / SUBX
  if ((op & 0x0130u) == 0x0100u) {
    const bool prev_z = (sr_ & FLAG_Z) != 0;
    if ((op & 0x0008u) == 0) { // Dn, Dn
      const uint32_t res =
          is_add ? add_with_flags(d_[reg], d_[ea_reg], size, true, true)
                 : sub_with_flags(d_[reg], d_[ea_reg], size, true, true);
      if (res == 0 && prev_z)
        sr_ |= FLAG_Z;
      d_[reg] = (d_[reg] & ~size_mask(size)) | res;
      return (size == Size::Long) ? 8 : 4;
    }
    // -(Ay), -(Ax)
    a_[ea_reg] -= addr_increment(ea_reg, size);
    const uint32_t src = dcache_read(a_[ea_reg], size);
    a_[reg] -= addr_increment(reg, size);
    const uint32_t dst = dcache_read(a_[reg], size);
    const uint32_t res = is_add ? add_with_flags(dst, src, size, true, true)
                                : sub_with_flags(dst, src, size, true, true);
    if (res == 0 && prev_z)
      sr_ |= FLAG_Z;
    dcache_write(a_[reg], size, res);
    return (size == Size::Long) ? 30 : 18;
  }

  if ((opmode & 0x4u) == 0) { // <ea> op Dn -> Dn
    const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, size);
    const uint32_t src = read_ea(ea, size);
    const uint32_t res = is_add
                             ? add_with_flags(d_[reg], src, size, false, true)
                             : sub_with_flags(d_[reg], src, size, false, true);
    d_[reg] = (d_[reg] & ~size_mask(size)) | res;
    const uint32_t base =
        (size == Size::Long)
            ? ((ea_mode <= 1 || (ea_mode == 7 && ea_reg == 4)) ? 8u : 6u)
            : 4u;
    return base + ea.cycles;
  }

  // Dn op <ea> -> <ea>
  ResolvedEA ea{};
  const uint32_t dst = read_modify_write_ea(ea_mode, ea_reg, size, ea);
  const uint32_t res = is_add ? add_with_flags(dst, d_[reg], size, false, true)
                              : sub_with_flags(dst, d_[reg], size, false, true);
  write_ea(ea, size, res);
  return ((size == Size::Long) ? 12u : 8u) + ea.cycles;
}

uint32_t M68k::exec_group_b(uint16_t op) {
  const uint8_t reg = (op >> 9) & 0x7u;
  const uint8_t opmode = (op >> 6) & 0x7u;
  const uint8_t ea_mode = (op >> 3) & 0x7u;
  const uint8_t ea_reg = op & 0x7u;

  // CMPA
  if (opmode == 3 || opmode == 7) {
    const Size size = (opmode == 3) ? Size::Word : Size::Long;
    const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, size);
    const uint32_t src = sign_extend_to_32(read_ea(ea, size), size);
    (void)sub_with_flags(a_[reg], src, Size::Long, false, false);
    return 6 + ea.cycles;
  }

  const Size size = decode_size_00_01_10(opmode & 0x3u);

  // CMPM (Ay)+, (Ax)+
  if ((op & 0x0138u) == 0x0108u) {
    const uint32_t src = dcache_read(a_[ea_reg], size);
    a_[ea_reg] += addr_increment(ea_reg, size);
    const uint32_t dst = dcache_read(a_[reg], size);
    a_[reg] += addr_increment(reg, size);
    (void)sub_with_flags(dst, src, size, false, false);
    return (size == Size::Long) ? 20 : 12;
  }

  if ((opmode & 0x4u) == 0) { // CMP <ea>, Dn
    const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, size);
    const uint32_t src = read_ea(ea, size);
    (void)sub_with_flags(d_[reg], src, size, false, false);
    return ((size == Size::Long) ? 6u : 4u) + ea.cycles;
  }

  // EOR Dn, <ea>
  ResolvedEA ea{};
  const uint32_t dst = read_modify_write_ea(ea_mode, ea_reg, size, ea);
  const uint32_t res = (dst ^ d_[reg]) & size_mask(size);
  write_ea(ea, size, res);
  update_nz_flags(res, size);
  if (ea_mode == 0) {
    return (size == Size::Long) ? 8u : 4u;
  }
  return ((size == Size::Long) ? 12u : 8u) + ea.cycles;
}

uint32_t M68k::exec_group_c(uint16_t op) {
  const uint8_t size_bits = (op >> 6) & 0x3u;
  const uint8_t reg = (op >> 9) & 0x7u;
  const uint8_t ea_mode = (op >> 3) & 0x7u;
  const uint8_t ea_reg = op & 0x7u;

  // ABCD
  if ((op & 0x01F0u) == 0x0100u) {
    if ((op & 0x0008u) == 0) {
      const uint8_t res = static_cast<uint8_t>(exec_bcd_add(
          static_cast<uint8_t>(d_[reg]), static_cast<uint8_t>(d_[ea_reg])));
      d_[reg] = (d_[reg] & 0xFFFFFF00u) | res;
      return 6;
    }
    a_[ea_reg] -= addr_increment(ea_reg, Size::Byte);
    const uint8_t src =
        static_cast<uint8_t>(dcache_read(a_[ea_reg], Size::Byte));
    a_[reg] -= addr_increment(reg, Size::Byte);
    const uint8_t dst = static_cast<uint8_t>(dcache_read(a_[reg], Size::Byte));
    const uint8_t res = static_cast<uint8_t>(exec_bcd_add(dst, src));
    dcache_write(a_[reg], Size::Byte, res);
    return 18;
  }

  // EXG
  if ((op & 0x0130u) == 0x0100u) {
    const uint8_t mode = (op >> 3) & 0x1Fu;
    if (mode == 0x08u) { // Dx, Dy
      std::swap(d_[reg], d_[ea_reg]);
      return 6;
    }
    if (mode == 0x09u) { // Ax, Ay
      std::swap(a_[reg], a_[ea_reg]);
      return 6;
    }
    if (mode == 0x11u) { // Dx, Ay
      std::swap(d_[reg], a_[ea_reg]);
      return 6;
    }
  }

  // MULU.W / MULS.W
  if (size_bits == 3) {
    const bool is_signed = (op & 0x0100u) != 0;
    const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Word);
    const uint16_t src = static_cast<uint16_t>(read_ea(ea, Size::Word));
    uint32_t res = 0;
    if (is_signed) {
      res = static_cast<uint32_t>(
          static_cast<int32_t>(static_cast<int16_t>(d_[reg] & 0xFFFFu)) *
          static_cast<int32_t>(static_cast<int16_t>(src)));
    } else {
      res = (d_[reg] & 0xFFFFu) * static_cast<uint32_t>(src);
    }
    d_[reg] = res;
    update_nz_flags(res, Size::Long);
    uint32_t mul_ops = 0;
    if (is_signed) {
      const uint32_t shifted = static_cast<uint32_t>(src) << 1;
      for (unsigned b = 0; b < 16u; ++b) {
        if (((shifted >> b) & 1u) != ((shifted >> (b + 1u)) & 1u)) {
          ++mul_ops;
        }
      }
    } else {
      for (unsigned b = 0; b < 16u; ++b) {
        if ((src & (1u << b)) != 0u) {
          ++mul_ops;
        }
      }
    }
    return 38u + 2u * mul_ops + ea.cycles;
  }

  // AND
  const Size size = decode_size_00_01_10(size_bits);
  if ((op & 0x0100u) == 0) { // AND <ea>, Dn
    const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, size);
    const uint32_t res = (d_[reg] & read_ea(ea, size)) & size_mask(size);
    d_[reg] = (d_[reg] & ~size_mask(size)) | res;
    update_nz_flags(res, size);
    const uint32_t base =
        (size == Size::Long)
            ? ((ea_mode <= 1 || (ea_mode == 7 && ea_reg == 4)) ? 8u : 6u)
            : 4u;
    return base + ea.cycles;
  }
  ResolvedEA ea{};
  const uint32_t dst = read_modify_write_ea(ea_mode, ea_reg, size, ea);
  const uint32_t res = (dst & d_[reg]) & size_mask(size);
  write_ea(ea, size, res);
  update_nz_flags(res, size);
  return ((size == Size::Long) ? 12u : 8u) + ea.cycles;
}

uint32_t M68k::exec_shift(uint8_t type, bool left, uint32_t val, uint32_t count,
                          Size size) {
  const uint32_t mask = size_mask(size);
  const uint32_t sbit = size_sign_bit(size);
  const uint8_t width = static_cast<uint8_t>(static_cast<uint8_t>(size) * 8u);
  uint32_t res = val & mask;

  sr_ &= static_cast<uint16_t>(~(FLAG_C | FLAG_V | FLAG_Z | FLAG_N));
  if (count == 0) {
    if (type == 2 &&
        (sr_ & FLAG_X) != 0) { // ROXL/ROXR with count 0 copies X to C
      sr_ |= FLAG_C;
    }
    if (res == 0)
      sr_ |= FLAG_Z;
    if ((res & sbit) != 0)
      sr_ |= FLAG_N;
    return res;
  }

  bool last_out = false;
  bool overflow = false;
  uint32_t x_bit = (sr_ & FLAG_X) ? 1u : 0u;

  for (uint32_t i = 0; i < count; ++i) {
    if (left) {
      last_out = (res & sbit) != 0;
      const uint32_t old_sign = res & sbit;
      res = (res << 1) & mask;
      if (type == 2) { // ROXL
        res |= x_bit;
        x_bit = last_out ? 1u : 0u;
      } else if (type == 3) { // ROL
        if (last_out)
          res |= 1u;
      } else if (type == 0) { // ASL
        if ((res & sbit) != old_sign)
          overflow = true;
      }
    } else {
      last_out = (res & 1u) != 0;
      const uint32_t sign = res & sbit;
      res >>= 1;
      if (type == 0 && sign != 0) { // ASR
        res |= sbit;
      } else if (type == 2) { // ROXR
        if (x_bit != 0)
          res |= sbit;
        x_bit = last_out ? 1u : 0u;
      } else if (type == 3) { // ROR
        if (last_out)
          res |= (1u << (width - 1u));
      }
    }
  }

  if (last_out)
    sr_ |= FLAG_C;
  if (type != 3) { // ROL/ROR do not affect X
    if (last_out)
      sr_ |= FLAG_X;
    else
      sr_ &= static_cast<uint16_t>(~FLAG_X);
  }
  if (overflow)
    sr_ |= FLAG_V;
  if (res == 0)
    sr_ |= FLAG_Z;
  if ((res & sbit) != 0)
    sr_ |= FLAG_N;
  return res;
}

uint32_t M68k::exec_bitfield(uint16_t op) {
  const uint16_t ext = fetch16();
  const uint8_t ea_mode = (op >> 3) & 0x7u;
  const uint8_t ea_reg = op & 0x7u;
  const uint8_t kind = (op >> 8) & 0x7u;
  const uint8_t reg = (ext >> 12) & 0x7u;
  const int32_t offset = (ext & 0x0800u)
                             ? static_cast<int32_t>(d_[(ext >> 6) & 0x7u])
                             : static_cast<int32_t>((ext >> 6) & 0x1Fu);
  uint32_t width = (ext & 0x0020u) ? (d_[ext & 0x7u] & 0x1Fu) : (ext & 0x1Fu);
  if (width == 0)
    width = 32;

  const uint64_t field_mask =
      (width == 32) ? 0xFFFFFFFFull : ((1ull << width) - 1ull);
  uint64_t field_val = 0;
  ResolvedEA ea{};
  uint32_t base_byte = 0;
  uint32_t bit_off = 0;
  uint32_t num_bytes = 0;

  if (ea_mode == 0) {
    const uint32_t start_bit = static_cast<uint32_t>(offset) & 31u;
    const uint32_t v = d_[ea_reg];
    for (uint32_t i = 0; i < width; ++i) {
      const uint32_t b = 31u - ((start_bit + i) & 31u);
      field_val = (field_val << 1) | ((v >> b) & 1u);
    }
  } else {
    ea = resolve_ea(ea_mode, ea_reg, Size::Byte);
    const int32_t byte_delta =
        (offset >= 0) ? (offset >> 3) : -((-offset + 7) >> 3);
    base_byte =
        static_cast<uint32_t>(static_cast<int32_t>(ea.addr) + byte_delta);
    bit_off = static_cast<uint32_t>(offset - byte_delta * 8);
    num_bytes = (bit_off + width + 7u) / 8u;
    uint64_t raw = 0;
    for (uint32_t i = 0; i < num_bytes; ++i) {
      raw = (raw << 8) | (dcache_read(base_byte + i, Size::Byte) & 0xFFu);
    }
    const uint32_t shift_down = num_bytes * 8u - (bit_off + width);
    field_val = (raw >> shift_down) & field_mask;
  }

  uint64_t new_field = field_val;
  bool modify = false;
  uint64_t flag_val = field_val;

  switch (kind) {
  case 0: // BFTST
    break;
  case 1: // BFEXTU
    d_[reg] = static_cast<uint32_t>(field_val);
    break;
  case 2: // BFCHG
    new_field = field_val ^ field_mask;
    modify = true;
    break;
  case 3: // BFEXTS
    if ((field_val & (1ull << (width - 1u))) != 0 && width < 32) {
      d_[reg] =
          static_cast<uint32_t>(field_val | (~field_mask & 0xFFFFFFFFull));
    } else {
      d_[reg] = static_cast<uint32_t>(field_val);
    }
    break;
  case 4: // BFCLR
    new_field = 0;
    modify = true;
    break;
  case 5: { // BFFFO
    uint32_t first_one = width;
    for (uint32_t i = 0; i < width; ++i) {
      if ((field_val & (1ull << (width - 1u - i))) != 0) {
        first_one = i;
        break;
      }
    }
    d_[reg] = static_cast<uint32_t>(offset + static_cast<int32_t>(first_one));
    break;
  }
  case 6: // BFSET
    new_field = field_mask;
    modify = true;
    break;
  case 7: // BFINS
    new_field = static_cast<uint64_t>(d_[reg]) & field_mask;
    flag_val = new_field;
    modify = true;
    break;
  }

  if (modify) {
    if (ea_mode == 0) {
      const uint32_t start_bit = static_cast<uint32_t>(offset) & 31u;
      uint32_t v = d_[ea_reg];
      for (uint32_t i = 0; i < width; ++i) {
        const uint32_t b = 31u - ((start_bit + i) & 31u);
        const uint32_t bit =
            static_cast<uint32_t>((new_field >> (width - 1u - i)) & 1u);
        v = (v & ~(1u << b)) | (bit << b);
      }
      d_[ea_reg] = v;
    } else {
      uint64_t raw = 0;
      for (uint32_t i = 0; i < num_bytes; ++i) {
        raw = (raw << 8) | (dcache_read(base_byte + i, Size::Byte) & 0xFFu);
      }
      const uint32_t shift_down = num_bytes * 8u - (bit_off + width);
      raw = (raw & ~(field_mask << shift_down)) | (new_field << shift_down);
      for (uint32_t i = 0; i < num_bytes; ++i) {
        const uint8_t b =
            static_cast<uint8_t>((raw >> ((num_bytes - 1u - i) * 8u)) & 0xFFu);
        dcache_write(base_byte + i, Size::Byte, b);
      }
    }
  }

  sr_ &= static_cast<uint16_t>(~(FLAG_C | FLAG_V | FLAG_Z | FLAG_N));
  if (flag_val == 0)
    sr_ |= FLAG_Z;
  if ((flag_val & (1ull << (width - 1u))) != 0)
    sr_ |= FLAG_N;
  return 12 + ea.cycles;
}

uint32_t M68k::exec_group_e(uint16_t op) {
  const uint8_t size_bits = (op >> 6) & 0x3u;
  const bool left = (op & 0x0100u) != 0;

  // 68020 bitfield instructions (0xE8C0..0xEFFF where bits 7..6 == 11 and bit
  // 11 == 1)
  if (size_bits == 3 && (op & 0x0800u) != 0 && is_020()) {
    return exec_bitfield(op);
  }

  // Memory shift/rotate (always Word, count = 1)
  if (size_bits == 3) {
    const uint8_t type = (op >> 9) & 0x3u;
    const uint8_t ea_mode = (op >> 3) & 0x7u;
    const uint8_t ea_reg = op & 0x7u;
    ResolvedEA ea{};
    const uint32_t val = read_modify_write_ea(ea_mode, ea_reg, Size::Word, ea);
    const uint32_t res = exec_shift(type, left, val, 1, Size::Word);
    write_ea(ea, Size::Word, res);
    return 8 + ea.cycles;
  }

  // Register shift/rotate
  const Size size = decode_size_00_01_10(size_bits);
  const uint8_t type = (op >> 3) & 0x3u;
  const uint8_t reg = op & 0x7u;
  const uint8_t count_field = (op >> 9) & 0x7u;
  const uint32_t count = ((op & 0x0020u) != 0)
                             ? (d_[count_field] & 63u)
                             : (count_field == 0 ? 8u : count_field);
  const uint32_t res = exec_shift(type, left, d_[reg], count, size);
  d_[reg] = (d_[reg] & ~size_mask(size)) | res;
  return ((size == Size::Long) ? 8u : 6u) + 2u * count;
}

namespace {

double fpu_ext96_to_double(uint32_t hi, uint64_t mant) {
  const bool neg = (hi & 0x80000000u) != 0;
  const int exp = static_cast<int>((hi >> 16) & 0x7FFFu);
  if (exp == 0 && mant == 0)
    return neg ? -0.0 : 0.0;
  if (exp == 0x7FFF) {
    if ((mant & 0x7FFFFFFFFFFFFFFFull) == 0)
      return neg ? -INFINITY : INFINITY;
    return NAN;
  }
  const double val = std::ldexp(static_cast<double>(mant), exp - 16383 - 63);
  return neg ? -val : val;
}

void fpu_double_to_ext96(double v, uint32_t &out_hi, uint64_t &out_mant) {
  uint64_t bits = 0;
  std::memcpy(&bits, &v, sizeof(bits));
  const uint32_t sign = static_cast<uint32_t>((bits >> 63) & 1u) << 31;
  if (std::isnan(v)) {
    out_hi = sign | 0x7FFF0000u;
    out_mant = 0xFFFFFFFFFFFFFFFFull;
    return;
  }
  if (std::isinf(v)) {
    out_hi = sign | 0x7FFF0000u;
    out_mant = 0x8000000000000000ull;
    return;
  }
  if (v == 0.0) {
    out_hi = sign;
    out_mant = 0;
    return;
  }
  int exp2 = 0;
  const double m = std::frexp(std::fabs(v), &exp2); // m in [0.5, 1.0)
  const int ext_exp = exp2 + 16382;
  if (ext_exp <= 0) {
    out_hi = sign;
    out_mant = 0;
    return;
  }
  if (ext_exp >= 0x7FFF) {
    out_hi = sign | 0x7FFF0000u;
    out_mant = 0x8000000000000000ull;
    return;
  }
  out_hi = sign | (static_cast<uint32_t>(ext_exp) << 16);
  out_mant = static_cast<uint64_t>(std::ldexp(m, 64));
}

bool fpu_test_cc(uint8_t cc, uint32_t fpsr) {
  const bool n = (fpsr & (1u << 27)) != 0;
  const bool z = (fpsr & (1u << 26)) != 0;
  const bool nan = (fpsr & (1u << 24)) != 0;
  switch (cc & 0x0Fu) {
  case 0x00:
    return false; // F
  case 0x01:
    return z; // EQ
  case 0x02:
    return !nan && !z && !n; // OGT
  case 0x03:
    return !nan && (z || !n); // OGE
  case 0x04:
    return !nan && !z && n; // OLT
  case 0x05:
    return !nan && (z || n); // OLE
  case 0x06:
    return !nan && !z; // OGL
  case 0x07:
    return !nan; // OR
  case 0x08:
    return nan; // UN
  case 0x09:
    return nan || z; // UEQ
  case 0x0A:
    return nan || (!z && !n); // UGT
  case 0x0B:
    return nan || z || !n; // UGE
  case 0x0C:
    return nan || (!z && n); // ULT
  case 0x0D:
    return nan || z || n; // ULE
  case 0x0E:
    return !z; // NE
  case 0x0F:
    return true; // T
  }
  return false;
}

} // namespace

uint32_t M68k::exec_mmu(uint16_t op) {
  if (!is_supervisor()) {
    raise_exception(8);
    return 34;
  }
  const uint8_t ea_mode = (op >> 3) & 0x7u;
  const uint8_t ea_reg = op & 0x7u;
  const uint16_t ext = fetch16();
  const uint8_t top = static_cast<uint8_t>((ext >> 13) & 0x7u);

  // PMOVE: top == 0 (TT0/TT1), top == 2 (TC/SRP/CRP), top == 3 (MMUSR)
  if (top == 0u || top == 2u || top == 3u) {
    const bool to_ea = (ext & 0x0200u) != 0u;
    const uint8_t preg = static_cast<uint8_t>((ext >> 10) & 0x7u);

    if (top == 3u && preg == 0u) { // MMUSR (16-bit)
      const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Word);
      if (to_ea) {
        write_ea(ea, Size::Word, mmu_sr_);
      } else {
        mmu_sr_ = static_cast<uint16_t>(read_ea(ea, Size::Word));
      }
      return 12 + ea.cycles;
    }

    if (top == 0u && (preg == 2u || preg == 3u)) { // TT0 / TT1 (32-bit)
      uint32_t &tt = (preg == 2u) ? mmu_tt0_ : mmu_tt1_;
      const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Long);
      if (to_ea) {
        write_ea(ea, Size::Long, tt);
      } else {
        tt = read_ea(ea, Size::Long);
      }
      return 12 + ea.cycles;
    }

    if (top == 2u) {
      if (preg == 0u) { // TC (32-bit)
        const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Long);
        if (to_ea) {
          write_ea(ea, Size::Long, mmu_tc_);
        } else {
          mmu_tc_ = read_ea(ea, Size::Long);
        }
        return 12 + ea.cycles;
      }
      if (preg == 2u || preg == 3u) { // SRP / CRP (64-bit)
        uint64_t &rp = (preg == 2u) ? mmu_srp_ : mmu_crp_;
        const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Long);
        if (to_ea) {
          dcache_write(ea.addr, Size::Long, static_cast<uint32_t>(rp >> 32));
          dcache_write(ea.addr + 4u, Size::Long,
                       static_cast<uint32_t>(rp & 0xFFFFFFFFu));
        } else {
          const uint32_t hi = dcache_read(ea.addr, Size::Long);
          const uint32_t lo = dcache_read(ea.addr + 4u, Size::Long);
          rp = (static_cast<uint64_t>(hi) << 32) | lo;
        }
        return 16 + ea.cycles;
      }
    }
    return 12;
  }

  // PFLUSH / PLOAD (top == 1)
  if (top == 1u) {
    const uint8_t mode = static_cast<uint8_t>((ext >> 10) & 0x7u);
    if (mode == 0u || mode == 6u) {
      // PLOAD or PFLUSH fc, mask, <ea> -> consume <ea>
      (void)resolve_ea(ea_mode, ea_reg, Size::Long);
    }
    return 12;
  }

  // PTEST (top == 4)
  if (top == 4u) {
    const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Long);
    const bool is_write = (ext & 0x0200u) == 0u; // RW bit: 1 = read, 0 = write
    bool ci = false;
    uint16_t sr = 0;
    uint32_t desc_addr = 0;
    (void)translate_mmu_addr(ea.addr, is_write, ci, &sr, &desc_addr);
    mmu_sr_ = sr;
    if ((ext & 0x0100u) != 0u) { // A bit: load last descriptor address into An
      const uint8_t areg = static_cast<uint8_t>((ext >> 5) & 0x7u);
      a_[areg] = desc_addr;
    }
    return 20 + ea.cycles;
  }

  raise_exception(11);
  return 34;
}

uint32_t M68k::exec_fpu(uint16_t op) {
  const uint8_t type = (op >> 6) & 0x7u;
  const uint8_t ea_mode = (op >> 3) & 0x7u;
  const uint8_t ea_reg = op & 0x7u;

  auto update_fpcc = [&](double v) {
    fpsr_ &= ~0x0F000000u;
    if (std::isnan(v)) {
      fpsr_ |= (1u << 24);
    } else {
      if (std::signbit(v))
        fpsr_ |= (1u << 27);
      if (v == 0.0)
        fpsr_ |= (1u << 26);
      if (std::isinf(v))
        fpsr_ |= (1u << 25);
    }
  };

  if (type == 2) { // FBcc.W (and FNOP when op==0xF280 && disp==0)
    fpu_initialized_ = true;
    const int16_t disp = static_cast<int16_t>(fetch16());
    const uint8_t cc = op & 0x3Fu;
    if (fpu_test_cc(cc, fpsr_)) {
      pc_ = static_cast<uint32_t>(static_cast<int32_t>(instr_pc_ + 2u) + disp);
      return 16;
    }
    return 12;
  }

  if (type == 3) { // FBcc.L
    fpu_initialized_ = true;
    const int32_t disp = static_cast<int32_t>(fetch32());
    const uint8_t cc = op & 0x3Fu;
    if (fpu_test_cc(cc, fpsr_)) {
      pc_ = static_cast<uint32_t>(static_cast<int32_t>(instr_pc_ + 2u) + disp);
      return 16;
    }
    return 12;
  }

  if (type == 4) { // FSAVE <ea> -> 4-byte Null frame or 60-byte MC68882 Idle
                   // frame ($1F380000)
    if (!fpu_initialized_) {
      if (ea_mode == 4) {
        a_[ea_reg] -= 4u;
        dcache_write(a_[ea_reg], Size::Long, 0u);
      } else {
        const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Long);
        write_ea(ea, Size::Long, 0u);
      }
      return 16;
    }
    constexpr uint32_t k68882IdleHeader =
        0x1F380000u; // Version $1F, size $38 (56 bytes)
    uint32_t addr = 0;
    if (ea_mode == 4) {
      a_[ea_reg] -= 60u;
      addr = a_[ea_reg];
    } else {
      addr = resolve_ea(ea_mode, ea_reg, Size::Long).addr;
    }
    dcache_write(addr, Size::Long, k68882IdleHeader);
    for (uint32_t off = 4u; off < 60u; off += 4u) {
      dcache_write(addr + off, Size::Long, 0u);
    }
    return 28;
  }

  if (type == 5) { // FRESTORE <ea>
    uint32_t fmt = 0;
    if (ea_mode == 3) {
      fmt = dcache_read(a_[ea_reg], Size::Long);
      a_[ea_reg] += 4u;
    } else {
      const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Long);
      fmt = read_ea(ea, Size::Long);
    }
    const uint32_t frame_bytes = (fmt >> 16) & 0xFFu;
    if ((fmt & 0xFF000000u) == 0) {
      fpu_initialized_ = false;
      fp_.fill(0.0);
      fpcr_ = 0;
      fpsr_ = 0;
      fpiar_ = 0;
    } else {
      fpu_initialized_ = true;
      if (ea_mode == 3 && frame_bytes > 0) {
        a_[ea_reg] += frame_bytes;
      }
    }
    return 16;
  }

  if (type == 1) { // FScc / FDBcc / FTRAPcc
    fpu_initialized_ = true;
    const uint16_t ext = fetch16();
    const bool cond = fpu_test_cc(static_cast<uint8_t>(ext & 0x3Fu), fpsr_);
    if (ea_mode == 1) { // FDBcc Dn, disp16
      const int16_t disp = static_cast<int16_t>(fetch16());
      if (!cond) {
        const uint16_t cnt = static_cast<uint16_t>((d_[ea_reg] & 0xFFFFu) - 1u);
        d_[ea_reg] = (d_[ea_reg] & 0xFFFF0000u) | cnt;
        if (cnt != 0xFFFFu) {
          pc_ = static_cast<uint32_t>(static_cast<int32_t>(instr_pc_ + 4u) +
                                      disp);
        }
      }
      return 14;
    }
    if (ea_mode == 7 && ea_reg >= 2) { // FTRAPcc
      if (ea_reg == 2)
        (void)fetch16();
      else if (ea_reg == 3)
        (void)fetch32();
      if (cond)
        raise_exception(7);
      return 12;
    }
    const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Byte);
    write_ea(ea, Size::Byte, cond ? 0xFFu : 0x00u);
    return 8 + ea.cycles;
  }

  if (type != 0) {
    raise_exception(11);
    return 34;
  }

  // type == 0: cpGEN
  fpu_initialized_ = true;
  const uint16_t cmd = fetch16();
  const uint8_t top = static_cast<uint8_t>((cmd >> 13) & 0x7u);

  auto read_ext96_ea = [&](uint8_t mode, uint8_t reg) -> double {
    if (mode == 7 && reg == 4) {
      const uint32_t hi = fetch32();
      const uint64_t mant =
          (static_cast<uint64_t>(fetch32()) << 32) | fetch32();
      return fpu_ext96_to_double(hi, mant);
    }
    uint32_t addr = 0;
    if (mode == 3) {
      addr = a_[reg];
      a_[reg] += 12u;
    } else if (mode == 4) {
      a_[reg] -= 12u;
      addr = a_[reg];
    } else {
      addr = resolve_ea(mode, reg, Size::Long).addr;
    }
    const uint32_t hi = dcache_read(addr, Size::Long);
    const uint64_t mant =
        (static_cast<uint64_t>(dcache_read(addr + 4u, Size::Long)) << 32) |
        dcache_read(addr + 8u, Size::Long);
    return fpu_ext96_to_double(hi, mant);
  };

  auto write_ext96_ea = [&](uint8_t mode, uint8_t reg, double val) {
    uint32_t addr = 0;
    if (mode == 3) {
      addr = a_[reg];
      a_[reg] += 12u;
    } else if (mode == 4) {
      a_[reg] -= 12u;
      addr = a_[reg];
    } else {
      addr = resolve_ea(mode, reg, Size::Long).addr;
    }
    uint32_t hi = 0;
    uint64_t mant = 0;
    fpu_double_to_ext96(val, hi, mant);
    dcache_write(addr, Size::Long, hi);
    dcache_write(addr + 4u, Size::Long, static_cast<uint32_t>(mant >> 32));
    dcache_write(addr + 8u, Size::Long, static_cast<uint32_t>(mant));
  };

  auto read_src_fmt = [&](uint8_t fmt) -> double {
    switch (fmt) {
    case 0: { // Long
      const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Long);
      return static_cast<double>(static_cast<int32_t>(read_ea(ea, Size::Long)));
    }
    case 1: { // Single
      const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Long);
      const uint32_t bits = read_ea(ea, Size::Long);
      float f = 0.0f;
      std::memcpy(&f, &bits, sizeof(f));
      return static_cast<double>(f);
    }
    case 2: // Extended (96-bit)
      return read_ext96_ea(ea_mode, ea_reg);
    case 3: { // Packed-Decimal Real (96-bit BCD)
      uint32_t w0 = 0, w1 = 0, w2 = 0;
      if (ea_mode == 7 && ea_reg == 4) {
        w0 = fetch32();
        w1 = fetch32();
        w2 = fetch32();
      } else {
        uint32_t addr = 0;
        if (ea_mode == 3) {
          addr = a_[ea_reg];
          a_[ea_reg] += 12u;
        } else if (ea_mode == 4) {
          a_[ea_reg] -= 12u;
          addr = a_[ea_reg];
        } else
          addr = resolve_ea(ea_mode, ea_reg, Size::Long).addr;
        w0 = dcache_read(addr, Size::Long);
        w1 = dcache_read(addr + 4u, Size::Long);
        w2 = dcache_read(addr + 8u, Size::Long);
      }
      if ((w0 & 0x7FFF0000u) == 0x7FFF0000u) {
        return (w1 != 0 || w2 != 0)
                   ? std::numeric_limits<double>::quiet_NaN()
                   : ((w0 & 0x80000000u)
                          ? -std::numeric_limits<double>::infinity()
                          : std::numeric_limits<double>::infinity());
      }
      int exp = static_cast<int>((w0 >> 24) & 0xFu) * 100 +
                static_cast<int>((w0 >> 20) & 0xFu) * 10 +
                static_cast<int>((w0 >> 16) & 0xFu);
      if ((w0 & 0x40000000u) != 0u)
        exp = -exp;
      double mant = static_cast<double>(w0 & 0xFu);
      double scale = 0.1;
      for (int i = 7; i >= 0; --i) {
        mant += static_cast<double>((w1 >> (i * 4)) & 0xFu) * scale;
        scale *= 0.1;
      }
      for (int i = 7; i >= 0; --i) {
        mant += static_cast<double>((w2 >> (i * 4)) & 0xFu) * scale;
        scale *= 0.1;
      }
      double res = mant * std::pow(10.0, exp);
      return ((w0 & 0x80000000u) != 0u) ? -res : res;
    }
    case 4: { // Word
      const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Word);
      return static_cast<double>(static_cast<int16_t>(read_ea(ea, Size::Word)));
    }
    case 5: { // Double (64-bit)
      uint64_t bits = 0;
      if (ea_mode == 7 && ea_reg == 4) {
        bits = (static_cast<uint64_t>(fetch32()) << 32) | fetch32();
      } else {
        uint32_t addr = 0;
        if (ea_mode == 3) {
          addr = a_[ea_reg];
          a_[ea_reg] += 8u;
        } else if (ea_mode == 4) {
          a_[ea_reg] -= 8u;
          addr = a_[ea_reg];
        } else
          addr = resolve_ea(ea_mode, ea_reg, Size::Long).addr;
        bits = (static_cast<uint64_t>(dcache_read(addr, Size::Long)) << 32) |
               dcache_read(addr + 4u, Size::Long);
      }
      double d = 0.0;
      std::memcpy(&d, &bits, sizeof(d));
      return d;
    }
    case 6: { // Byte
      const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Byte);
      return static_cast<double>(static_cast<int8_t>(read_ea(ea, Size::Byte)));
    }
    default:
      return 0.0;
    }
  };

  // FMOVECR #rom_offset, FPn (cmd & 0xFC00 == 0x5C00)
  if ((cmd & 0xFC00u) == 0x5C00u) {
    const uint8_t dst = (cmd >> 7) & 0x7u;
    const uint8_t rom_off = cmd & 0x7Fu;
    double val = 0.0;
    switch (rom_off) {
    case 0x00:
      val = 3.14159265358979323846;
      break;
    case 0x0B:
      val = 0.30102999566398119521;
      break; // log10(2)
    case 0x0C:
      val = 2.71828182845904523536;
      break; // e
    case 0x0D:
      val = 1.44269504088896340736;
      break; // log2(e)
    case 0x0E:
      val = 0.43429448190325182765;
      break; // log10(e)
    case 0x0F:
      val = 0.0;
      break;
    case 0x30:
      val = 0.69314718055994530942;
      break; // ln(2)
    case 0x31:
      val = 2.30258509299404568402;
      break; // ln(10)
    case 0x32:
      val = 1.0;
      break;
    case 0x33:
      val = 10.0;
      break;
    case 0x34:
      val = 100.0;
      break;
    case 0x35:
      val = 1e4;
      break;
    case 0x36:
      val = 1e8;
      break;
    case 0x37:
      val = 1e16;
      break;
    case 0x38:
      val = 1e32;
      break;
    case 0x39:
      val = 1e64;
      break;
    case 0x3A:
      val = 1e128;
      break;
    case 0x3B:
      val = 1e256;
      break;
    default:
      val = 0.0;
      break;
    }
    fp_[dst] = val;
    update_fpcc(val);
    return 12;
  }

  // FMOVE FPn, <ea> (top == 3)
  if (top == 3) {
    const uint8_t src_fp = (cmd >> 7) & 0x7u;
    const uint8_t fmt = (cmd >> 10) & 0x7u;
    const double val = fp_[src_fp];
    switch (fmt) {
    case 0: { // Long
      const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Long);
      write_ea(ea, Size::Long,
               static_cast<uint32_t>(static_cast<int32_t>(std::llrint(val))));
      break;
    }
    case 1: { // Single
      const float f = static_cast<float>(val);
      uint32_t bits = 0;
      std::memcpy(&bits, &f, sizeof(bits));
      const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Long);
      write_ea(ea, Size::Long, bits);
      break;
    }
    case 2: // Extended
      write_ext96_ea(ea_mode, ea_reg, val);
      break;
    case 3:
    case 7: { // Packed-Decimal Real (96-bit BCD)
      uint32_t addr = 0;
      if (ea_mode == 3) {
        addr = a_[ea_reg];
        a_[ea_reg] += 12u;
      } else if (ea_mode == 4) {
        a_[ea_reg] -= 12u;
        addr = a_[ea_reg];
      } else
        addr = resolve_ea(ea_mode, ea_reg, Size::Long).addr;
      uint32_t w0 = std::signbit(val) ? 0x80000000u : 0u;
      uint32_t w1 = 0, w2 = 0;
      const double av = std::fabs(val);
      if (std::isnan(av)) {
        w0 |= 0x7FFF0000u;
        w1 = 0xFFFFFFFFu;
        w2 = 0xFFFFFFFFu;
      } else if (std::isinf(av)) {
        w0 |= 0x7FFF0000u;
      } else if (av > 0.0) {
        int exp10 = static_cast<int>(std::floor(std::log10(av)));
        double norm = av / std::pow(10.0, exp10);
        if (norm >= 10.0) {
          norm *= 0.1;
          ++exp10;
        }
        if (exp10 < 0) {
          w0 |= 0x40000000u;
          exp10 = -exp10;
        }
        const uint32_t e_clamped = static_cast<uint32_t>(std::min(exp10, 999));
        w0 |= ((e_clamped / 100u) % 10u) << 24;
        w0 |= ((e_clamped / 10u) % 10u) << 20;
        w0 |= (e_clamped % 10u) << 16;
        uint32_t d0 =
            static_cast<uint32_t>(std::clamp(static_cast<int>(norm), 0, 9));
        w0 |= d0;
        norm = (norm - d0) * 10.0;
        for (int i = 7; i >= 0; --i) {
          uint32_t d = static_cast<uint32_t>(
              std::clamp(static_cast<int>(norm + 1e-12), 0, 9));
          w1 |= (d << (i * 4));
          norm = std::max(0.0, (norm - d) * 10.0);
        }
        for (int i = 7; i >= 0; --i) {
          uint32_t d = static_cast<uint32_t>(
              std::clamp(static_cast<int>(norm + 1e-12), 0, 9));
          w2 |= (d << (i * 4));
          norm = std::max(0.0, (norm - d) * 10.0);
        }
      }
      dcache_write(addr, Size::Long, w0);
      dcache_write(addr + 4u, Size::Long, w1);
      dcache_write(addr + 8u, Size::Long, w2);
      break;
    }
    case 4: { // Word
      const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Word);
      write_ea(ea, Size::Word,
               static_cast<uint16_t>(static_cast<int16_t>(std::llrint(val))));
      break;
    }
    case 5: { // Double
      uint64_t bits = 0;
      std::memcpy(&bits, &val, sizeof(bits));
      uint32_t addr = 0;
      if (ea_mode == 3) {
        addr = a_[ea_reg];
        a_[ea_reg] += 8u;
      } else if (ea_mode == 4) {
        a_[ea_reg] -= 8u;
        addr = a_[ea_reg];
      } else
        addr = resolve_ea(ea_mode, ea_reg, Size::Long).addr;
      dcache_write(addr, Size::Long, static_cast<uint32_t>(bits >> 32));
      dcache_write(addr + 4u, Size::Long, static_cast<uint32_t>(bits));
      break;
    }
    case 6: { // Byte
      const ResolvedEA ea = resolve_ea(ea_mode, ea_reg, Size::Byte);
      write_ea(ea, Size::Byte,
               static_cast<uint8_t>(static_cast<int8_t>(std::llrint(val))));
      break;
    }
    default:
      break;
    }
    return 16;
  }

  // FMOVE FPCR/FPSR/FPIAR <-> <ea> (top == 4 or 5)
  if (top == 4 || top == 5) {
    const bool to_mem = (top == 5);
    const uint8_t regsel = (cmd >> 10) & 0x7u;
    uint32_t *regs[3] = {&fpcr_, &fpsr_, &fpiar_};
    if (ea_mode == 0 || ea_mode == 1) {
      const uint8_t idx = (regsel & 4u) ? 0 : ((regsel & 2u) ? 1 : 2);
      uint32_t &gp = (ea_mode == 0) ? d_[ea_reg] : a_[ea_reg];
      if (to_mem)
        gp = *regs[idx];
      else
        *regs[idx] = gp;
    } else {
      uint32_t count = 0;
      for (int b = 0; b < 3; ++b)
        if ((regsel & (4u >> b)) != 0)
          ++count;
      uint32_t addr = 0;
      if (ea_mode == 4) {
        a_[ea_reg] -= count * 4u;
        addr = a_[ea_reg];
      } else if (ea_mode == 3) {
        addr = a_[ea_reg];
        a_[ea_reg] += count * 4u;
      } else
        addr = resolve_ea(ea_mode, ea_reg, Size::Long).addr;
      for (int b = 0; b < 3; ++b) {
        if ((regsel & (4u >> b)) != 0) {
          if (to_mem)
            dcache_write(addr, Size::Long, *regs[b]);
          else
            *regs[b] = dcache_read(addr, Size::Long);
          addr += 4u;
        }
      }
    }
    return 16;
  }

  // FMOVEM.X (top == 6 or 7)
  // mode (bits 12..11): 0=static predec, 1=dynamic predec, 2=static
  // postinc/ctrl, 3=dynamic postinc/ctrl
  if (top == 6 || top == 7) {
    const bool to_mem = (top == 7);
    const uint8_t mode = (cmd >> 11) & 0x3u;
    const bool predec = (mode == 0 || mode == 1);
    const uint8_t mask =
        (mode == 1 || mode == 3)
            ? static_cast<uint8_t>(d_[(cmd >> 4) & 0x7u] & 0xFFu)
            : static_cast<uint8_t>(cmd & 0xFFu);
    uint32_t count = 0;
    for (int i = 0; i < 8; ++i)
      if ((mask & (1u << i)) != 0)
        ++count;
    uint32_t addr = 0;
    if (ea_mode == 4) {
      addr = a_[ea_reg];
    } else if (ea_mode == 3) {
      addr = a_[ea_reg];
      a_[ea_reg] += count * 12u;
    } else {
      addr = resolve_ea(ea_mode, ea_reg, Size::Long).addr;
    }
    if (predec && ea_mode == 4) {
      for (int fp = 7; fp >= 0; --fp) {
        if ((mask & (1u << fp)) != 0) {
          addr -= 12u;
          if (to_mem) {
            uint32_t hi = 0;
            uint64_t mant = 0;
            fpu_double_to_ext96(fp_[fp], hi, mant);
            dcache_write(addr, Size::Long, hi);
            dcache_write(addr + 4u, Size::Long,
                         static_cast<uint32_t>(mant >> 32));
            dcache_write(addr + 8u, Size::Long, static_cast<uint32_t>(mant));
          } else {
            const uint32_t hi = dcache_read(addr, Size::Long);
            const uint64_t mant =
                (static_cast<uint64_t>(dcache_read(addr + 4u, Size::Long))
                 << 32) |
                dcache_read(addr + 8u, Size::Long);
            fp_[fp] = fpu_ext96_to_double(hi, mant);
          }
        }
      }
      a_[ea_reg] = addr;
    } else {
      for (int fp = 0; fp < 8; ++fp) {
        if ((mask & (0x80u >> fp)) != 0) {
          if (to_mem) {
            uint32_t hi = 0;
            uint64_t mant = 0;
            fpu_double_to_ext96(fp_[fp], hi, mant);
            dcache_write(addr, Size::Long, hi);
            dcache_write(addr + 4u, Size::Long,
                         static_cast<uint32_t>(mant >> 32));
            dcache_write(addr + 8u, Size::Long, static_cast<uint32_t>(mant));
          } else {
            const uint32_t hi = dcache_read(addr, Size::Long);
            const uint64_t mant =
                (static_cast<uint64_t>(dcache_read(addr + 4u, Size::Long))
                 << 32) |
                dcache_read(addr + 8u, Size::Long);
            fp_[fp] = fpu_ext96_to_double(hi, mant);
          }
          addr += 12u;
        }
      }
    }
    return 16 + 8 * count;
  }

  // top == 0 (FPm -> FPn) or top == 2 (<ea> -> FPn)
  const bool rm = (cmd & 0x4000u) != 0;
  const uint8_t src_field = (cmd >> 10) & 0x7u;
  const uint8_t dst_fp = (cmd >> 7) & 0x7u;
  const uint8_t opmode = cmd & 0x7Fu;
  const double src = rm ? read_src_fmt(src_field) : fp_[src_field];
  double res = fp_[dst_fp];

  switch (opmode) {
  case 0x00:
  case 0x40:
  case 0x44:
    res = src;
    break; // FMOVE / FSMOVE / FDMOVE
  case 0x01:
    res = std::rint(src);
    break; // FINT
  case 0x02:
    res = std::sinh(src);
    break; // FSINH
  case 0x03:
    res = std::trunc(src);
    break; // FINTRZ
  case 0x04:
  case 0x41:
  case 0x45:
    res = std::sqrt(src);
    break; // FSQRT / FSSQRT / FDSQRT
  case 0x06:
    res = std::log1p(src);
    break; // FLOGNP1
  case 0x08:
    res = std::exp(src) - 1.0;
    break; // FETOXM1
  case 0x09:
    res = std::tanh(src);
    break; // FTANH
  case 0x0A:
    res = std::atan(src);
    break; // FATAN
  case 0x0C:
    res = std::asin(src);
    break; // FASIN
  case 0x0D:
    res = std::atanh(src);
    break; // FATANH
  case 0x0E:
    res = std::sin(src);
    break; // FSIN
  case 0x0F:
    res = std::tan(src);
    break; // FTAN
  case 0x10:
    res = std::exp(src);
    break; // FETOX
  case 0x11:
    res = std::exp2(src);
    break; // FTWOTOX
  case 0x12:
    res = std::pow(10.0, src);
    break; // FTENTOX
  case 0x14:
    res = std::log(src);
    break; // FLOGN
  case 0x15:
    res = std::log10(src);
    break; // FLOG10
  case 0x16:
    res = std::log2(src);
    break; // FLOG2
  case 0x18:
  case 0x58:
  case 0x5C:
    res = std::fabs(src);
    break; // FABS / FSABS / FDABS
  case 0x19:
    res = std::cosh(src);
    break; // FCOSH
  case 0x1A:
  case 0x5A:
  case 0x5E:
    res = -src;
    break; // FNEG / FSNEG / FDNEG
  case 0x1C:
    res = std::acos(src);
    break; // FACOS
  case 0x1D:
    res = std::cos(src);
    break; // FCOS
  case 0x1E: {
    int e = 0;
    (void)std::frexp(src, &e);
    res = (src == 0.0) ? 0.0 : static_cast<double>(e - 1);
    break; // FGETEXP
  }
  case 0x1F: {
    int e = 0;
    res = std::frexp(src, &e) * 2.0;
    break; // FGETMAN
  }
  case 0x20:
  case 0x24:
  case 0x60:
  case 0x64:
    res = fp_[dst_fp] / src;
    break;     // FDIV / FSGLDIV / FSDIV / FDDIV
  case 0x21: { // FMOD
    res = std::fmod(fp_[dst_fp], src);
    if (src != 0.0 && std::isfinite(fp_[dst_fp]) && std::isfinite(src)) {
      const int64_t q = static_cast<int64_t>(std::trunc(fp_[dst_fp] / src));
      const uint8_t qbyte =
          static_cast<uint8_t>(((q < 0) ? 0x80u : 0u) |
                               (static_cast<uint64_t>(std::llabs(q)) & 0x7Fu));
      fpsr_ = (fpsr_ & ~0x00FF0000u) | (static_cast<uint32_t>(qbyte) << 16);
    }
    break;
  }
  case 0x22:
  case 0x62:
  case 0x66:
    res = fp_[dst_fp] + src;
    break; // FADD / FSADD / FDADD
  case 0x23:
  case 0x27:
  case 0x63:
  case 0x67:
    res = fp_[dst_fp] * src;
    break;     // FMUL / FSGLMUL / FSMUL / FDMUL
  case 0x25: { // FREM
    res = std::remainder(fp_[dst_fp], src);
    if (src != 0.0 && std::isfinite(fp_[dst_fp]) && std::isfinite(src)) {
      const int64_t q = static_cast<int64_t>(std::llrint(fp_[dst_fp] / src));
      const uint8_t qbyte =
          static_cast<uint8_t>(((q < 0) ? 0x80u : 0u) |
                               (static_cast<uint64_t>(std::llabs(q)) & 0x7Fu));
      fpsr_ = (fpsr_ & ~0x00FF0000u) | (static_cast<uint32_t>(qbyte) << 16);
    }
    break;
  }
  case 0x26:
    res = std::ldexp(fp_[dst_fp], static_cast<int>(src));
    break; // FSCALE
  case 0x28:
  case 0x68:
  case 0x6C:
    res = fp_[dst_fp] - src;
    break; // FSUB / FSSUB / FDSUB
  case 0x30:
  case 0x31:
  case 0x32:
  case 0x33:
  case 0x34:
  case 0x35:
  case 0x36:
  case 0x37: // FSINCOS
    fp_[opmode & 0x7u] = std::cos(src);
    res = std::sin(src);
    break;
  case 0x38: // FCMP
    update_fpcc(fp_[dst_fp] - src);
    return 16;
  case 0x3A: // FTST
    update_fpcc(src);
    return 12;
  default:
    break;
  }

  fp_[dst_fp] = res;
  update_fpcc(res);
  return 16;
}

} // namespace amiga
