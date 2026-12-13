#include "amiga/bus.hpp"
#include "amiga/m68k.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;

namespace {

class FlatBus final : public amiga::Bus {
public:
    void clear() { mem_.clear(); }

    uint8_t read8(uint32_t addr) override {
        const auto it = mem_.find(addr & 0x00FFFFFFu);
        return it != mem_.end() ? it->second : 0x00u;
    }

    uint16_t read16(uint32_t addr) override {
        return static_cast<uint16_t>((static_cast<uint16_t>(read8(addr)) << 8) |
                                     static_cast<uint16_t>(read8(addr + 1u)));
    }

    uint32_t read32(uint32_t addr) override {
        return (static_cast<uint32_t>(read16(addr)) << 16) |
               static_cast<uint32_t>(read16(addr + 2u));
    }

    void write8(uint32_t addr, uint8_t val) override {
        mem_[addr & 0x00FFFFFFu] = val;
    }

    void write16(uint32_t addr, uint16_t val) override {
        write8(addr, static_cast<uint8_t>(val >> 8));
        write8(addr + 1u, static_cast<uint8_t>(val & 0xFFu));
    }

    void write32(uint32_t addr, uint32_t val) override {
        write16(addr, static_cast<uint16_t>(val >> 16));
        write16(addr + 2u, static_cast<uint16_t>(val & 0xFFFFu));
    }

private:
    std::unordered_map<uint32_t, uint8_t> mem_;
};

struct CpuState {
    uint32_t d[8]{};
    uint32_t a[7]{};
    uint32_t usp = 0;
    uint32_t ssp = 0;
    uint32_t sr = 0;
    uint32_t pc = 0;
    uint32_t pf0 = 0;
    uint32_t pf1 = 0;
    std::vector<std::pair<uint32_t, uint16_t>> ram;
};

uint32_t read_u32(const uint8_t* p, size_t& off) {
    uint32_t v = 0;
    std::memcpy(&v, p + off, 4);
    off += 4;
    return v;
}

uint16_t read_u16(const uint8_t* p, size_t& off) {
    uint16_t v = 0;
    std::memcpy(&v, p + off, 2);
    off += 2;
    return v;
}

CpuState parse_state(const uint8_t* buf, size_t& off) {
    CpuState st;
    (void)read_u32(buf, off);
    if (read_u32(buf, off) != 0x01234567u) {
        std::cerr << "Invalid state magic in vector file.\n";
        std::exit(EXIT_FAILURE);
    }
    for (int i = 0; i < 8; ++i) st.d[i] = read_u32(buf, off);
    for (int i = 0; i < 7; ++i) st.a[i] = read_u32(buf, off);
    st.usp = read_u32(buf, off);
    st.ssp = read_u32(buf, off);
    st.sr = read_u32(buf, off);
    st.pc = read_u32(buf, off);
    st.pf0 = read_u32(buf, off);
    st.pf1 = read_u32(buf, off);
    const uint32_t num_rams = read_u32(buf, off);
    st.ram.reserve(num_rams);
    for (uint32_t i = 0; i < num_rams; ++i) {
        const uint32_t addr = read_u32(buf, off);
        const uint16_t data = read_u16(buf, off);
        st.ram.emplace_back(addr, data);
    }
    return st;
}

struct TestResult {
    uint32_t total = 0;
    uint32_t skipped_trace = 0;
    uint32_t skipped_addr_err = 0;
    uint32_t skipped_model_diff = 0;
    uint32_t clean_total = 0;
    uint32_t clean_pass = 0;
    uint32_t clean_exact_cyc = 0;
    std::string first_failure;
};

struct LoadedTest {
    std::string name;
    CpuState init;
    CpuState fin;
    uint32_t expected_cycles = 0;
    bool has_addr_err = false;
};

std::vector<LoadedTest> load_vector_file(const std::string& path) {
    std::vector<LoadedTest> tests;
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs) return tests;
    const size_t sz = static_cast<size_t>(ifs.tellg());
    ifs.seekg(0);
    std::vector<uint8_t> buf(sz);
    ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(sz));

    size_t off = 0;
    if (read_u32(buf.data(), off) != 0x1A3F5D71u) return tests;
    const uint32_t num_tests = read_u32(buf.data(), off);
    tests.reserve(num_tests);

    for (uint32_t ti = 0; ti < num_tests; ++ti) {
        (void)read_u32(buf.data(), off);
        if (read_u32(buf.data(), off) != 0xABC12367u) break;
        (void)read_u32(buf.data(), off);
        (void)read_u32(buf.data(), off);
        const uint32_t slen = read_u32(buf.data(), off);
        std::string name(reinterpret_cast<const char*>(buf.data() + off), slen);
        off += slen;

        CpuState init = parse_state(buf.data(), off);
        CpuState fin = parse_state(buf.data(), off);

        (void)read_u32(buf.data(), off);
        if (read_u32(buf.data(), off) != 0x456789ABu) break;
        const uint32_t expected_cycles = read_u32(buf.data(), off);
        const uint32_t num_transactions = read_u32(buf.data(), off);
        bool has_addr_err = false;
        for (uint32_t tri = 0; tri < num_transactions; ++tri) {
            const uint8_t tw = buf[off];
            off += 5;
            if (tw == 4u || tw == 5u) has_addr_err = true;
            if (tw != 0u) off += 20;
        }
        if (expected_cycles == 0) continue;
        tests.push_back(LoadedTest{std::move(name), std::move(init), std::move(fin), expected_cycles, has_addr_err});
    }
    return tests;
}

TestResult run_tests_for_model(const std::vector<LoadedTest>& tests,
                               amiga::M68k::CpuModel model,
                               const std::string& fname) {
    TestResult res;
    FlatBus bus;
    const bool is_020_plus = (model != amiga::M68k::CpuModel::M68000);
    const bool is_chk_or_trap_exc_file =
        (fname.find("CHK") != std::string::npos ||
         fname.find("DIV") != std::string::npos ||
         fname.find("TRAP") != std::string::npos ||
         fname.find("ILLEGAL") != std::string::npos ||
         fname.find("STOP") != std::string::npos ||
         fname.find("RTE") != std::string::npos ||
         fname.find("RESET") != std::string::npos ||
         fname.find("SR") != std::string::npos ||
         fname.find("USP") != std::string::npos);

    for (const auto& t : tests) {
        res.total++;
        if ((t.init.sr & 0x8000u) != 0u) {
            res.skipped_trace++;
            continue;
        }
        if (t.has_addr_err) {
            res.skipped_addr_err++;
            continue;
        }
        if (is_020_plus) {
            // 68020/030 has M-bit (0x1000) in SR, 4-word exception frames, and 32-bit addresses.
            if ((t.init.sr & 0x1000u) != 0u) {
                res.skipped_model_diff++;
                continue;
            }
            if (is_chk_or_trap_exc_file &&
                (t.fin.ssp != t.init.ssp || (t.fin.sr & 0x2000u) != (t.init.sr & 0x2000u))) {
                res.skipped_model_diff++;
                continue;
            }
            if ((fname.find("toSR") != std::string::npos || fname.find("STOP") != std::string::npos) &&
                t.fin.ssp != t.init.ssp) {
                res.skipped_model_diff++;
                continue;
            }
            if (fname.find("Bcc") != std::string::npos && ((t.fin.pc & 1u) != 0u || t.fin.ssp != t.init.ssp)) {
                res.skipped_model_diff++;
                continue;
            }
            // 68020/030 decodes scale (bits 10..9) and full extension (bit 8) in (d8, An/PC, Xn).
            if (t.name.find("(d8,") != std::string::npos) {
                res.skipped_model_diff++;
                continue;
            }
        }

        res.clean_total++;
        bus.clear();
        for (const auto& [addr, data] : t.init.ram) {
            bus.write16(addr & 0x00FFFFFFu, data);
        }

        amiga::M68k cpu(bus);
        cpu.set_cpu_model(model);
        cpu.set_sr(static_cast<uint16_t>(t.init.sr));
        cpu.set_usp(t.init.usp);
        cpu.set_ssp(t.init.ssp);
        for (int i = 0; i < 8; ++i) cpu.set_d(static_cast<unsigned>(i), t.init.d[i]);
        for (int i = 0; i < 7; ++i) cpu.set_a(static_cast<unsigned>(i), t.init.a[i]);
        cpu.set_pc((t.init.pc - 4u) & 0x00FFFFFFu);

        const uint32_t actual_cycles = cpu.step();

        const uint16_t sr_cmp_mask = is_020_plus ? 0xEFFFu : 0xFFFFu;
        bool ok = ((cpu.sr() & sr_cmp_mask) == (static_cast<uint16_t>(t.fin.sr) & sr_cmp_mask)) &&
                  (cpu.usp() == t.fin.usp) &&
                  (cpu.ssp() == t.fin.ssp);
        for (int i = 0; i < 8 && ok; ++i) {
            if (cpu.d(static_cast<unsigned>(i)) != t.fin.d[i]) ok = false;
        }
        for (int i = 0; i < 7 && ok; ++i) {
            if (cpu.a(static_cast<unsigned>(i)) != t.fin.a[i]) ok = false;
        }

        const uint32_t expected_pc = (cpu.halted() ? t.fin.pc : (t.fin.pc - 4u)) & 0x00FFFFFFu;
        const uint32_t actual_pc = cpu.pc() & 0x00FFFFFFu;
        if (actual_pc != expected_pc) ok = false;

        for (const auto& [addr, data] : t.fin.ram) {
            if (!ok) break;
            if (bus.read16(addr & 0x00FFFFFFu) != data) ok = false;
        }

        if (ok) {
            res.clean_pass++;
            if (actual_cycles == t.expected_cycles) res.clean_exact_cyc++;
        } else if (res.first_failure.empty()) {
            res.first_failure = t.name;
        }
    }
    return res;
}

bool run_020_030_extension_vectors() {
    struct TimingCheck {
        amiga::M68k::CpuModel model;
        uint32_t cyc_nop;
        uint32_t cyc_shift32;
        uint32_t cyc_mulu_l;
        uint32_t cyc_divu_l;
        uint32_t cyc_rts;
    };

    const TimingCheck checks[] = {
        {amiga::M68k::CpuModel::M68EC020, 2u, 6u, 41u, 78u, 10u},
        {amiga::M68k::CpuModel::M68030,   2u, 4u, 38u, 72u,  8u},
    };

    for (const auto& chk : checks) {
        FlatBus bus;
        amiga::M68k cpu(bus);
        cpu.set_cpu_model(chk.model);
        cpu.set_sr(0x2000u);
        cpu.set_ssp(0x00020000u);

        // 1. NOP + barrel shifter LSL.L #31, D0 + MULU.L D1, D0 + DIVU.L D2, D0 + RTS
        bus.write16(0x1000, 0x4E71);  // NOP
        bus.write16(0x1002, 0xE188);  // LSL.L #8, D0
        bus.write16(0x1004, 0x4C01);  // MULU.L D1, D0
        bus.write16(0x1006, 0x0000);
        bus.write16(0x1008, 0x4C42);  // DIVU.L D2, D0
        bus.write16(0x100A, 0x0000);
        bus.write16(0x100C, 0x4E75);  // RTS

        // 2. EXTB.L D3 + BFEXTU D4{4:8}, D5 + Scaled Indexed (D3*4)
        bus.write16(0x2000, 0x49C3);  // EXTB.L D3
        bus.write16(0x2002, 0xE9C4);  // BFEXTU D4{4:8}, D5 (ext: 0x5108)
        bus.write16(0x2004, 0x5108);
        bus.write16(0x2006, 0x2030);  // MOVE.L (0, A0, D3.L*4), D0
        bus.write16(0x2008, 0x3C00);  // D3.L, scale=4 (0x0400), disp=0

        bus.write32(0x00010000u + 8u, 0xCAFEBABEu);
        bus.write32(0x0001FFFCu, 0x00002000u);  // return addr for RTS
        cpu.set_ssp(0x0001FFFCu);

        cpu.set_d(0, 1u);
        cpu.set_d(1, 0x00010002u);
        cpu.set_d(2, 3u);
        cpu.set_d(3, 0x000000FFu);  // EXTB.L -> -1 (0xFFFFFFFF)
        cpu.set_d(4, 0x0AB00000u);  // bits 4..11 (from MSB) = 0xAB
        cpu.set_a(0, 0x00010000u);
        cpu.set_pc(0x1000u);

        if (cpu.step() != chk.cyc_nop) return false;
        if (cpu.step() != chk.cyc_shift32 || cpu.d(0) != 0x100u) return false;
        if (cpu.step() != chk.cyc_mulu_l || cpu.d(0) != 0x01000200u) return false;
        if (cpu.step() != chk.cyc_divu_l || cpu.d(0) != (0x01000200u / 3u)) return false;
        if (cpu.step() != chk.cyc_rts || cpu.pc() != 0x2000u) return false;

        cpu.step();  // EXTB.L
        if (cpu.d(3) != 0xFFFFFFFFu) return false;
        cpu.step();  // BFEXTU
        if (cpu.d(5) != 0xABu) return false;

        cpu.set_d(3, 2u);
        cpu.step();  // MOVE.L (0, A0, D3.L*4), D0 -> reads A0 + 8
        if (cpu.d(0) != 0xCAFEBABEu) return false;
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    const char* dir = (argc >= 2) ? argv[1] : "/tmp/sst_m68000/v1";
    if (!fs::exists(dir)) {
        std::cerr << "Vector test directory not found: " << dir << "\n"
                  << "Clone https://github.com/SingleStepTests/m68000 to /tmp/sst_m68000 first.\n";
        return EXIT_FAILURE;
    }

    if (!run_020_030_extension_vectors()) {
        std::cerr << "68EC020/68030 extension & cycle table vector check FAILED.\n";
        return EXIT_FAILURE;
    }
    std::printf("68EC020/68030 extension & cycle table vectors: PASSED\n");

    std::vector<std::string> files;
    for (const auto& entry : fs::directory_iterator(dir)) {
        if (entry.path().extension() == ".bin") {
            files.push_back(entry.path().string());
        }
    }
    std::sort(files.begin(), files.end());

    struct ModelSummary {
        amiga::M68k::CpuModel model;
        const char* label;
        uint64_t sum_clean = 0;
        uint64_t sum_pass = 0;
        uint64_t sum_cyc = 0;
        uint32_t files_100pct = 0;
    };

    ModelSummary summaries[] = {
        {amiga::M68k::CpuModel::M68000,   "M68000 (A500/A600)",   0, 0, 0, 0},
        {amiga::M68k::CpuModel::M68EC020, "M68EC020 (A1200)",     0, 0, 0, 0},
        {amiga::M68k::CpuModel::M68030,   "M68030 (A4000)",       0, 0, 0, 0},
    };

    for (const auto& f : files) {
        const std::string fname = fs::path(f).filename().string();
        const auto tests = load_vector_file(f);
        for (auto& s : summaries) {
            const TestResult r = run_tests_for_model(tests, s.model, fname);
            s.sum_clean += r.clean_total;
            s.sum_pass += r.clean_pass;
            s.sum_cyc += r.clean_exact_cyc;
            if (r.clean_total > 0 && r.clean_pass == r.clean_total) {
                s.files_100pct++;
            }
        }
    }

    bool all_ok = true;
    for (const auto& s : summaries) {
        const double pass_pct = s.sum_clean ? (100.0 * static_cast<double>(s.sum_pass) / static_cast<double>(s.sum_clean)) : 0.0;
        const double cyc_pct = s.sum_clean ? (100.0 * static_cast<double>(s.sum_cyc) / static_cast<double>(s.sum_clean)) : 0.0;
        if (s.model == amiga::M68k::CpuModel::M68000) {
            std::printf("%-20s : %llu / %llu (%.2f%%) state, %llu exact cyc (%.2f%%), %u / %zu files 100%%\n",
                        s.label,
                        static_cast<unsigned long long>(s.sum_pass),
                        static_cast<unsigned long long>(s.sum_clean), pass_pct,
                        static_cast<unsigned long long>(s.sum_cyc), cyc_pct,
                        s.files_100pct, files.size());
        } else {
            std::printf("%-20s : %llu / %llu (%.2f%%) state, %u / %zu files 100%%\n",
                        s.label,
                        static_cast<unsigned long long>(s.sum_pass),
                        static_cast<unsigned long long>(s.sum_clean), pass_pct,
                        s.files_100pct, files.size());
        }
        const uint32_t min_files = (s.model == amiga::M68k::CpuModel::M68000) ? 125u : 115u;
        const double min_pct = (s.model == amiga::M68k::CpuModel::M68000) ? 99.9 : 99.0;
        if (s.files_100pct < min_files || pass_pct < min_pct) {
            all_ok = false;
        }
    }

    return all_ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
