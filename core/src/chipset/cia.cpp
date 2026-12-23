#include "amiga/cia.hpp"

#include <algorithm>
#include <cstring>

namespace amiga {

Cia8520::Cia8520(uint8_t pra_reset, uint8_t pra_input_mask)
    : pra_reset_(pra_reset), pra_input_mask_(pra_input_mask) {
    reset();
}

void Cia8520::reset() {
    pra_ = pra_reset_;
    prb_ = 0xFF;
    ddra_ = 0x00;
    ddrb_ = 0x00;
    ta_counter_ = 0xFFFF;
    ta_latch_ = 0xFFFF;
    tb_counter_ = 0xFFFF;
    tb_latch_ = 0xFFFF;
    tod_ = 0;
    tod_alarm_ = 0;
    tod_latch_ = 0;
    tod_latched_ = false;
    tod_running_ = true;
    sdr_ = 0;
    sdr_tx_edges_ = 0;
    sdr_pending_ = false;
    pb6_out_ = false;
    pb7_out_ = false;
    pb6_pulse_ = 0;
    pb7_pulse_ = 0;
    ta_delay_ = 0;
    tb_delay_ = 0;
    icr_data_ = 0;
    icr_mask_ = 0;
    cra_ = 0;
    crb_ = 0;
    ack_pending_e_clocks_ = 0;
}

uint8_t Cia8520::port_a() const {
    return static_cast<uint8_t>((pra_ & ddra_) | (pra_input_mask_ & ~ddra_));
}

uint8_t Cia8520::port_b() const {
    uint8_t out = static_cast<uint8_t>((prb_ & ddrb_) | (0xFFu & ~ddrb_));
    if ((cra_ & 0x02u) != 0u) { // PBON: Timer A output on PB6
        const bool hi = ((cra_ & 0x04u) != 0u) ? pb6_out_ : (pb6_pulse_ > 0u);
        out = static_cast<uint8_t>((out & ~0x40u) | (hi ? 0x40u : 0x00u));
    }
    if ((crb_ & 0x02u) != 0u) { // PBON: Timer B output on PB7
        const bool hi = ((crb_ & 0x04u) != 0u) ? pb7_out_ : (pb7_pulse_ > 0u);
        out = static_cast<uint8_t>((out & ~0x80u) | (hi ? 0x80u : 0x00u));
    }
    return out;
}

void Cia8520::raise_icr(uint8_t bits) {
    icr_data_ = static_cast<uint8_t>(icr_data_ | (bits & 0x1Fu));
}

uint8_t Cia8520::read(uint8_t reg) {
    switch (reg & 0x0Fu) {
        case 0x0: return port_a();
        case 0x1: return port_b();
        case 0x2: return ddra_;
        case 0x3: return ddrb_;
        case 0x4: return static_cast<uint8_t>(ta_counter_ & 0xFFu);
        case 0x5: return static_cast<uint8_t>(ta_counter_ >> 8);
        case 0x6: return static_cast<uint8_t>(tb_counter_ & 0xFFu);
        case 0x7: return static_cast<uint8_t>(tb_counter_ >> 8);
        case 0x8: {
            const uint32_t v = tod_latched_ ? tod_latch_ : tod_;
            tod_latched_ = false;
            return static_cast<uint8_t>(v & 0xFFu);
        }
        case 0x9: {
            const uint32_t v = tod_latched_ ? tod_latch_ : tod_;
            return static_cast<uint8_t>((v >> 8) & 0xFFu);
        }
        case 0xA:
            if (!tod_latched_) {
                tod_latch_ = tod_;
                tod_latched_ = true;
            }
            return static_cast<uint8_t>((tod_latch_ >> 16) & 0xFFu);
        case 0xC: return sdr_;
        case 0xD: {
            const uint8_t ret = static_cast<uint8_t>((irq_active() ? 0x80u : 0x00u) | (icr_data_ & 0x1Fu));
            icr_data_ = 0;
            return ret;
        }
        case 0xE: return cra_;
        case 0xF: return crb_;
        default: return 0xFF;
    }
}

void Cia8520::write(uint8_t reg, uint8_t val) {
    switch (reg & 0x0Fu) {
        case 0x0: pra_ = val; break;
        case 0x1:
            prb_ = val;
            if (parallel_handshake_ && ddrb_ != 0u) {
                if (prb_tx_buf_.size() < 1024u * 1024u) {
                    prb_tx_buf_.push_back(port_b());
                }
                ack_pending_e_clocks_ = 4u;  // Pulse Centronics /ACK on CIA-A FLAG after ~5 us
            }
            break;
        case 0x2: ddra_ = val; break;
        case 0x3: ddrb_ = val; break;
        case 0x4: ta_latch_ = static_cast<uint16_t>((ta_latch_ & 0xFF00u) | val); break;
        case 0x5:
            ta_latch_ = static_cast<uint16_t>((ta_latch_ & 0x00FFu) | (static_cast<uint16_t>(val) << 8));
            if ((cra_ & 0x01u) == 0) {
                ta_counter_ = ta_latch_;
            }
            if ((cra_ & 0x08u) != 0) {  // One-shot: writing TAHI loads & starts timer
                ta_counter_ = ta_latch_;
                cra_ |= 0x01u;
            }
            break;
        case 0x6: tb_latch_ = static_cast<uint16_t>((tb_latch_ & 0xFF00u) | val); break;
        case 0x7:
            tb_latch_ = static_cast<uint16_t>((tb_latch_ & 0x00FFu) | (static_cast<uint16_t>(val) << 8));
            if ((crb_ & 0x01u) == 0) {
                tb_counter_ = tb_latch_;
            }
            if ((crb_ & 0x08u) != 0) {  // One-shot: writing TBHI loads & starts timer
                tb_counter_ = tb_latch_;
                crb_ |= 0x01u;
            }
            break;
        case 0x8:
            if ((crb_ & 0x80u) != 0) {
                tod_alarm_ = (tod_alarm_ & 0xFFFF00u) | val;
            } else {
                tod_ = (tod_ & 0xFFFF00u) | val;
                tod_running_ = true;
            }
            break;
        case 0x9:
            if ((crb_ & 0x80u) != 0) {
                tod_alarm_ = (tod_alarm_ & 0xFF00FFu) | (static_cast<uint32_t>(val) << 8);
            } else {
                tod_ = (tod_ & 0xFF00FFu) | (static_cast<uint32_t>(val) << 8);
            }
            break;
        case 0xA:
            if ((crb_ & 0x80u) != 0) {
                tod_alarm_ = (tod_alarm_ & 0x00FFFFu) | (static_cast<uint32_t>(val) << 16);
            } else {
                tod_ = (tod_ & 0x00FFFFu) | (static_cast<uint32_t>(val) << 16);
                tod_running_ = false;
            }
            break;
        case 0xC:
            sdr_ = val;
            if ((cra_ & 0x40u) != 0u) {
                if (sdr_tx_edges_ == 0u) {
                    sdr_tx_edges_ = 16u;
                } else {
                    sdr_pending_ = true;
                }
            }
            break;
        case 0xD:
            if ((val & 0x80u) != 0) {
                icr_mask_ = static_cast<uint8_t>(icr_mask_ | (val & 0x1Fu));
            } else {
                icr_mask_ = static_cast<uint8_t>(icr_mask_ & ~(val & 0x1Fu));
            }
            break;
        case 0xE: {
            const bool was_running = (cra_ & 0x01u) != 0u;
            const bool start_rising = !was_running && ((val & 0x01u) != 0u);
            cra_ = static_cast<uint8_t>(val & 0xEFu);
            if (start_rising) {
                pb6_out_ = true; // Toggle flip-flop resets high on START rising edge
            }
            if ((val & 0x40u) == 0u) {
                sdr_tx_edges_ = 0u;
                sdr_pending_ = false;
            }
            if ((val & 0x10u) != 0) {  // Force load
                ta_counter_ = ta_latch_;
                if (was_running) ta_delay_ = 1u;
            }
            break;
        }
        case 0xF: {
            const bool was_running = (crb_ & 0x01u) != 0u;
            const bool start_rising = !was_running && ((val & 0x01u) != 0u);
            crb_ = static_cast<uint8_t>(val & 0xEFu);
            if (start_rising) {
                pb7_out_ = true;
            }
            if ((val & 0x10u) != 0) {  // Force load
                tb_counter_ = tb_latch_;
                if (was_running) tb_delay_ = 1u;
            }
            break;
        }
        default: break;
    }
}

void Cia8520::tick_e_clocks(uint32_t e_clocks) {
    if (e_clocks == 0) return;

    if (pb6_pulse_ > 0u) {
        pb6_pulse_ = (e_clocks >= pb6_pulse_) ? 0u : static_cast<uint8_t>(pb6_pulse_ - e_clocks);
    }
    if (pb7_pulse_ > 0u) {
        pb7_pulse_ = (e_clocks >= pb7_pulse_) ? 0u : static_cast<uint8_t>(pb7_pulse_ - e_clocks);
    }

    if (ack_pending_e_clocks_ > 0u) {
        if (e_clocks >= ack_pending_e_clocks_) {
            ack_pending_e_clocks_ = 0u;
            raise_icr(0x10u);  // FLAG interrupt (/ACK from Centronics printer)
        } else {
            ack_pending_e_clocks_ -= e_clocks;
        }
    }

    auto step_timer = [](uint16_t& counter, uint16_t latch, uint8_t& cr, uint8_t& delay,
                         bool& pb_out, uint8_t& pb_pulse, uint32_t ticks) -> uint32_t {
        if ((cr & 0x01u) == 0 || ticks == 0u) return 0u;
        if (delay > 0u) {
            if (ticks <= delay) {
                delay = static_cast<uint8_t>(delay - ticks);
                return 0u;
            }
            ticks -= delay;
            delay = 0u;
        }
        const uint32_t period = (latch == 0u) ? 65536u : static_cast<uint32_t>(latch);
        uint32_t cur = (counter == 0u) ? 65536u : static_cast<uint32_t>(counter);
        if (ticks < cur) {
            counter = static_cast<uint16_t>(cur - ticks);
            return 0u;
        }
        uint32_t underflows = 0u;
        if ((cr & 0x08u) != 0u) {  // One-shot mode: stops on first underflow and reloads latch
            counter = latch;
            cr = static_cast<uint8_t>(cr & ~0x01u);
            underflows = 1u;
        } else {
            uint32_t rem = ticks - cur;
            underflows = 1u + (rem / period);
            rem %= period;
            counter = static_cast<uint16_t>((rem == 0u) ? latch : (period - rem));
        }
        if ((underflows & 1u) != 0u) {
            pb_out = !pb_out;
        }
        pb_pulse = 1u;
        return underflows;
    };

    uint32_t ta_underflows = 0u;
    if ((cra_ & 0x20u) == 0u) {
        ta_underflows = step_timer(ta_counter_, ta_latch_, cra_, ta_delay_, pb6_out_, pb6_pulse_, e_clocks);
        if (ta_underflows > 0u) {
            raise_icr(0x01u);
        }
    }
    if (ta_underflows > 0u && (cra_ & 0x40u) != 0u && sdr_tx_edges_ > 0u) {
        uint32_t rem = ta_underflows;
        while (rem > 0u && sdr_tx_edges_ > 0u) {
            if (rem >= sdr_tx_edges_) {
                rem -= sdr_tx_edges_;
                sdr_tx_edges_ = 0u;
                raise_icr(0x08u); // SP interrupt after 8 bits (16 Timer A underflows)
                if (sdr_pending_) {
                    sdr_pending_ = false;
                    sdr_tx_edges_ = 16u;
                }
            } else {
                sdr_tx_edges_ = static_cast<uint8_t>(sdr_tx_edges_ - rem);
                rem = 0u;
            }
        }
    }
    const uint8_t tb_mode = static_cast<uint8_t>(crb_ & 0x60u);
    if (tb_mode == 0x00u) {
        if (step_timer(tb_counter_, tb_latch_, crb_, tb_delay_, pb7_out_, pb7_pulse_, e_clocks) > 0u) {
            raise_icr(0x02u);
        }
    } else if ((tb_mode == 0x40u || tb_mode == 0x60u) && ta_underflows > 0u) {
        // Cascade mode: Timer B counts Timer A underflows.
        if (step_timer(tb_counter_, tb_latch_, crb_, tb_delay_, pb7_out_, pb7_pulse_, ta_underflows) > 0u) {
            raise_icr(0x02u);
        }
    }
}

void Cia8520::pulse_cnt(uint32_t edges) {
    if (edges == 0u) return;
    auto step_cnt = [](uint16_t& counter, uint16_t latch, uint8_t& cr, bool& pb_out, uint8_t& pb_pulse, uint32_t ticks) -> uint32_t {
        if ((cr & 0x01u) == 0u || ticks == 0u) return 0u;
        const uint32_t period = (latch == 0u) ? 65536u : static_cast<uint32_t>(latch);
        uint32_t cur = (counter == 0u) ? 65536u : static_cast<uint32_t>(counter);
        if (ticks < cur) {
            counter = static_cast<uint16_t>(cur - ticks);
            return 0u;
        }
        uint32_t underflows = 0u;
        if ((cr & 0x08u) != 0u) {
            counter = latch;
            cr = static_cast<uint8_t>(cr & ~0x01u);
            underflows = 1u;
        } else {
            uint32_t rem = ticks - cur;
            underflows = 1u + (rem / period);
            rem %= period;
            counter = static_cast<uint16_t>((rem == 0u) ? latch : (period - rem));
        }
        if ((underflows & 1u) != 0u) pb_out = !pb_out;
        pb_pulse = 1u;
        return underflows;
    };

    uint32_t ta_uf = 0u;
    if ((cra_ & 0x20u) != 0u) { // CRA bit 5 = 1: Timer A counts CNT edges
        ta_uf = step_cnt(ta_counter_, ta_latch_, cra_, pb6_out_, pb6_pulse_, edges);
        if (ta_uf > 0u) raise_icr(0x01u);
    }
    const uint8_t tb_mode = static_cast<uint8_t>(crb_ & 0x60u);
    if (tb_mode == 0x20u) { // CRB 6:5 = 01: Timer B counts CNT edges
        if (step_cnt(tb_counter_, tb_latch_, crb_, pb7_out_, pb7_pulse_, edges) > 0u) {
            raise_icr(0x02u);
        }
    } else if (tb_mode == 0x60u && ta_uf > 0u) { // CRB 6:5 = 11: Timer B counts TA underflows while CNT high
        if (step_cnt(tb_counter_, tb_latch_, crb_, pb7_out_, pb7_pulse_, ta_uf) > 0u) {
            raise_icr(0x02u);
        }
    }
}

void Cia8520::tick_tod() {
    if (!tod_running_) return;
    tod_ = (tod_ + 1u) & 0xFFFFFFu;
    if (tod_ == tod_alarm_) {
        raise_icr(0x04u);  // TOD Alarm interrupt
    }
}

size_t Cia8520::drain_parallel_tx(uint8_t* dst, size_t max_len) {
    if (prb_tx_buf_.empty()) return 0;
    if (!dst || max_len == 0) return prb_tx_buf_.size();
    const size_t n = std::min(max_len, prb_tx_buf_.size());
    std::memcpy(dst, prb_tx_buf_.data(), n);
    prb_tx_buf_.erase(prb_tx_buf_.begin(), prb_tx_buf_.begin() + static_cast<std::ptrdiff_t>(n));
    return n;
}

}  // namespace amiga
