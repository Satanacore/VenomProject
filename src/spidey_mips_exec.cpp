#include "recomp.h"
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <mutex>

extern "C" recomp_func_t* get_function(int32_t vram);
extern "C" recomp_func_t* spidey_find_static_func(int32_t vram);
extern "C" void osRecvMesg_recomp(uint8_t* rdram, recomp_context* ctx);
extern "C" void osStopThread_recomp(uint8_t* rdram, recomp_context* ctx);

// Single-core N64 mutual exclusion lock: prevents background overlay threads (e.g. comic JPEG decoder
// at 0x802467B8) from racing on shared RDRAM / heap with the main CGame::Run loop.
std::recursive_mutex g_spidey_n64_cpu_mtx;

namespace {

constexpr uint32_t kReturnSentinel = 0xDEADC0DEu;
constexpr uint32_t kStaticCodeStart = 0x80000400u;
constexpr uint32_t kStaticCodeEnd   = 0x800E3000u;

static inline uint32_t& fpr_u32(fpr* f, uint32_t idx) {
    return (idx & 1u) ? f[idx & ~1u].u32h : f[idx].u32l;
}

static inline float fpr_get_f32(fpr* f, uint32_t idx) {
    uint32_t bits = fpr_u32(f, idx);
    float v;
    std::memcpy(&v, &bits, 4);
    return v;
}

static inline void fpr_set_f32(fpr* f, uint32_t idx, float v) {
    uint32_t bits;
    std::memcpy(&bits, &v, 4);
    fpr_u32(f, idx) = bits;
}

static inline double fpr_get_f64(fpr* f, uint32_t idx) {
    return f[idx & ~1u].d;
}

static inline void fpr_set_f64(fpr* f, uint32_t idx, double v) {
    f[idx & ~1u].d = v;
}

static inline bool is_valid_code(uint32_t addr) {
    return addr >= 0x80000400u && addr < 0x80800000u && (addr & 3u) == 0u;
}

// Execute a single non-branch MIPS instruction (used for both normal steps and delay slots).
static void exec_insn(uint8_t* rdram, recomp_context* ctx, gpr* r, fpr* f, uint32_t insn, uint32_t pc, int& c1cs) {
    if (insn == 0) return; // nop
    const uint32_t op = insn >> 26;
    const uint32_t rs = (insn >> 21) & 31u;
    const uint32_t rt = (insn >> 16) & 31u;
    const uint32_t rd = (insn >> 11) & 31u;
    const uint32_t sa = (insn >> 6) & 31u;
    const uint32_t fn = insn & 63u;
    const int32_t  simm = (int16_t)(insn & 0xFFFFu);
    const uint32_t uimm = insn & 0xFFFFu;

    switch (op) {
        case 0x00: { // SPECIAL
            switch (fn) {
                case 0x00: r[rd] = S32(U32(r[rt]) << sa); break; // sll
                case 0x02: r[rd] = S32(U32(r[rt]) >> sa); break; // srl
                case 0x03: r[rd] = S32(S32(r[rt]) >> sa); break; // sra
                case 0x04: r[rd] = S32(U32(r[rt]) << (U32(r[rs]) & 31u)); break; // sllv
                case 0x06: r[rd] = S32(U32(r[rt]) >> (U32(r[rs]) & 31u)); break; // srlv
                case 0x07: r[rd] = S32(S32(r[rt]) >> (U32(r[rs]) & 31u)); break; // srav
                case 0x0C: break; // syscall
                case 0x0D: break; // break
                case 0x0F: break; // sync
                case 0x10: r[rd] = ctx->hi; break; // mfhi
                case 0x11: ctx->hi = r[rs]; break; // mthi
                case 0x12: r[rd] = ctx->lo; break; // mflo
                case 0x13: ctx->lo = r[rs]; break; // mtlo
                case 0x14: r[rd] = r[rt] << (U32(r[rs]) & 63u); break; // dsllv
                case 0x16: r[rd] = r[rt] >> (U32(r[rs]) & 63u); break; // dsrlv
                case 0x17: r[rd] = (gpr)(S64(r[rt]) >> (U32(r[rs]) & 63u)); break; // dsrav
                case 0x18: { // mult
                    int64_t res = (int64_t)S32(r[rs]) * (int64_t)S32(r[rt]);
                    ctx->lo = S32(res);
                    ctx->hi = S32(res >> 32);
                    break;
                }
                case 0x19: { // multu
                    uint64_t res = (uint64_t)U32(r[rs]) * (uint64_t)U32(r[rt]);
                    ctx->lo = S32(res);
                    ctx->hi = S32(res >> 32);
                    break;
                }
                case 0x1A: { // div
                    int32_t a = S32(r[rs]), b = S32(r[rt]);
                    if (b != 0) {
                        if (a == (int32_t)0x80000000 && b == -1) { ctx->lo = S32(a); ctx->hi = 0; }
                        else { ctx->lo = S32(a / b); ctx->hi = S32(a % b); }
                    }
                    break;
                }
                case 0x1B: { // divu
                    uint32_t a = U32(r[rs]), b = U32(r[rt]);
                    if (b != 0) { ctx->lo = S32(a / b); ctx->hi = S32(a % b); }
                    break;
                }
                case 0x1C: { // dmult
                    int64_t lo64, hi64;
                    DMULT(S64(r[rs]), S64(r[rt]), &lo64, &hi64);
                    ctx->lo = (gpr)lo64; ctx->hi = (gpr)hi64;
                    break;
                }
                case 0x1D: { // dmultu
                    uint64_t lo64, hi64;
                    DMULTU(r[rs], r[rt], &lo64, &hi64);
                    ctx->lo = lo64; ctx->hi = hi64;
                    break;
                }
                case 0x1E: { // ddiv
                    int64_t q, rem;
                    if (r[rt] != 0) { DDIV(S64(r[rs]), S64(r[rt]), &q, &rem); ctx->lo = (gpr)q; ctx->hi = (gpr)rem; }
                    break;
                }
                case 0x1F: { // ddivu
                    uint64_t q, rem;
                    if (r[rt] != 0) { DDIVU(r[rs], r[rt], &q, &rem); ctx->lo = q; ctx->hi = rem; }
                    break;
                }
                case 0x20: // add
                case 0x21: r[rd] = ADD32(r[rs], r[rt]); break; // addu
                case 0x22: // sub
                case 0x23: r[rd] = SUB32(r[rs], r[rt]); break; // subu
                case 0x24: r[rd] = r[rs] & r[rt]; break; // and
                case 0x25: r[rd] = r[rs] | r[rt]; break; // or
                case 0x26: r[rd] = r[rs] ^ r[rt]; break; // xor
                case 0x27: r[rd] = ~(r[rs] | r[rt]); break; // nor
                case 0x2A: r[rd] = (S64(r[rs]) < S64(r[rt])) ? 1u : 0u; break; // slt
                case 0x2B: r[rd] = (r[rs] < r[rt]) ? 1u : 0u; break; // sltu
                case 0x2C: // dadd
                case 0x2D: r[rd] = r[rs] + r[rt]; break; // daddu
                case 0x2E: // dsub
                case 0x2F: r[rd] = r[rs] - r[rt]; break; // dsubu
                case 0x38: r[rd] = r[rt] << sa; break; // dsll
                case 0x3A: r[rd] = r[rt] >> sa; break; // dsrl
                case 0x3B: r[rd] = (gpr)(S64(r[rt]) >> sa); break; // dsra
                case 0x3C: r[rd] = r[rt] << (sa + 32u); break; // dsll32
                case 0x3E: r[rd] = r[rt] >> (sa + 32u); break; // dsrl32
                case 0x3F: r[rd] = (gpr)(S64(r[rt]) >> (sa + 32u)); break; // dsra32
                default:
                    fprintf(stderr, "[MIPS_EXEC] Unhandled SPECIAL fn=0x%02X @ 0x%08X (insn=0x%08X)\n", fn, pc, insn);
                    break;
            }
            break;
        }
        case 0x08: // addi
        case 0x09: r[rt] = ADD32(r[rs], simm); break; // addiu
        case 0x0A: r[rt] = (S64(r[rs]) < (int64_t)simm) ? 1u : 0u; break; // slti
        case 0x0B: r[rt] = (r[rs] < (gpr)(int64_t)simm) ? 1u : 0u; break; // sltiu
        case 0x0C: r[rt] = r[rs] & uimm; break; // andi
        case 0x0D: r[rt] = r[rs] | uimm; break; // ori
        case 0x0E: r[rt] = r[rs] ^ uimm; break; // xori
        case 0x0F: r[rt] = S32(uimm << 16); break; // lui
        case 0x10: { // COP0
            if (rs == 0x00) { // mfc0
                if (rd == 12) r[rt] = cop0_status_read(ctx);
                else r[rt] = 0;
            } else if (rs == 0x04) { // mtc0
                if (rd == 12) cop0_status_write(ctx, r[rt]);
            }
            break;
        }
        case 0x11: { // COP1 (FPU)
            const uint32_t fmt = rs;
            const uint32_t ft  = rt;
            const uint32_t fs  = rd;
            const uint32_t fd  = sa;
            if (fmt == 0x00) { // mfc1
                r[rt] = S32(fpr_u32(f, fs));
            } else if (fmt == 0x01) { // dmfc1
                r[rt] = f[fs & ~1u].u64;
            } else if (fmt == 0x02) { // cfc1
                r[rt] = (fs == 31u) ? S32(get_cop1_cs() | (c1cs ? 0x00800000u : 0u)) : 0;
            } else if (fmt == 0x04) { // mtc1
                fpr_u32(f, fs) = U32(r[rt]);
            } else if (fmt == 0x05) { // dmtc1
                f[fs & ~1u].u64 = r[rt];
            } else if (fmt == 0x06) { // ctc1
                if (fs == 31u) set_cop1_cs(U32(r[rt]));
            } else if (fmt == 0x10) { // S (single precision)
                float a = fpr_get_f32(f, fs);
                float b = fpr_get_f32(f, ft);
                switch (fn) {
                    case 0x00: fpr_set_f32(f, fd, a + b); break;
                    case 0x01: fpr_set_f32(f, fd, a - b); break;
                    case 0x02: fpr_set_f32(f, fd, a * b); break;
                    case 0x03: fpr_set_f32(f, fd, a / b); break;
                    case 0x04: fpr_set_f32(f, fd, std::sqrtf(a)); break;
                    case 0x05: fpr_set_f32(f, fd, std::fabsf(a)); break;
                    case 0x06: fpr_set_f32(f, fd, a); break; // mov.s
                    case 0x07: fpr_set_f32(f, fd, -a); break; // neg.s
                    case 0x08: f[fd & ~1u].u64 = (uint64_t)(int64_t)std::llroundf(a); break; // round.l.s
                    case 0x09: f[fd & ~1u].u64 = (uint64_t)(int64_t)a; break; // trunc.l.s
                    case 0x0A: f[fd & ~1u].u64 = (uint64_t)(int64_t)std::ceilf(a); break; // ceil.l.s
                    case 0x0B: f[fd & ~1u].u64 = (uint64_t)(int64_t)std::floorf(a); break; // floor.l.s
                    case 0x0C: fpr_u32(f, fd) = (uint32_t)(int32_t)std::lroundf(a); break; // round.w.s
                    case 0x0D: fpr_u32(f, fd) = (uint32_t)(int32_t)a; break; // trunc.w.s
                    case 0x0E: fpr_u32(f, fd) = (uint32_t)(int32_t)std::ceilf(a); break; // ceil.w.s
                    case 0x0F: fpr_u32(f, fd) = (uint32_t)(int32_t)std::floorf(a); break; // floor.w.s
                    case 0x21: fpr_set_f64(f, fd, (double)a); break; // cvt.d.s
                    case 0x24: fpr_u32(f, fd) = (uint32_t)do_cvt_w_s(a); break; // cvt.w.s
                    case 0x25: f[fd & ~1u].u64 = (uint64_t)do_cvt_l_s(a); break; // cvt.l.s
                    default:
                        if (fn >= 0x30) { // c.cond.s
                            bool unord = std::isnan(a) || std::isnan(b);
                            bool eq    = !unord && (a == b);
                            bool lt    = !unord && (a < b);
                            c1cs = (((fn & 4u) && lt) || ((fn & 2u) && eq) || ((fn & 1u) && unord)) ? 1 : 0;
                        }
                        break;
                }
            } else if (fmt == 0x11) { // D (double precision)
                double a = fpr_get_f64(f, fs);
                double b = fpr_get_f64(f, ft);
                switch (fn) {
                    case 0x00: fpr_set_f64(f, fd, a + b); break;
                    case 0x01: fpr_set_f64(f, fd, a - b); break;
                    case 0x02: fpr_set_f64(f, fd, a * b); break;
                    case 0x03: fpr_set_f64(f, fd, a / b); break;
                    case 0x04: fpr_set_f64(f, fd, std::sqrt(a)); break;
                    case 0x05: fpr_set_f64(f, fd, std::fabs(a)); break;
                    case 0x06: fpr_set_f64(f, fd, a); break; // mov.d
                    case 0x07: fpr_set_f64(f, fd, -a); break; // neg.d
                    case 0x08: f[fd & ~1u].u64 = (uint64_t)(int64_t)std::llround(a); break;
                    case 0x09: f[fd & ~1u].u64 = (uint64_t)(int64_t)a; break;
                    case 0x0A: f[fd & ~1u].u64 = (uint64_t)(int64_t)std::ceil(a); break;
                    case 0x0B: f[fd & ~1u].u64 = (uint64_t)(int64_t)std::floor(a); break;
                    case 0x0C: fpr_u32(f, fd) = (uint32_t)(int32_t)std::lround(a); break;
                    case 0x0D: fpr_u32(f, fd) = (uint32_t)(int32_t)a; break;
                    case 0x0E: fpr_u32(f, fd) = (uint32_t)(int32_t)std::ceil(a); break;
                    case 0x0F: fpr_u32(f, fd) = (uint32_t)(int32_t)std::floor(a); break;
                    case 0x20: fpr_set_f32(f, fd, (float)a); break; // cvt.s.d
                    case 0x24: fpr_u32(f, fd) = (uint32_t)do_cvt_w_d(a); break; // cvt.w.d
                    case 0x25: f[fd & ~1u].u64 = (uint64_t)do_cvt_l_d(a); break; // cvt.l.d
                    default:
                        if (fn >= 0x30) { // c.cond.d
                            bool unord = std::isnan(a) || std::isnan(b);
                            bool eq    = !unord && (a == b);
                            bool lt    = !unord && (a < b);
                            c1cs = (((fn & 4u) && lt) || ((fn & 2u) && eq) || ((fn & 1u) && unord)) ? 1 : 0;
                        }
                        break;
                }
            } else if (fmt == 0x14) { // W (32-bit int -> float/double)
                int32_t iv = (int32_t)fpr_u32(f, fs);
                if (fn == 0x20) fpr_set_f32(f, fd, (float)iv);
                else if (fn == 0x21) fpr_set_f64(f, fd, (double)iv);
            } else if (fmt == 0x15) { // L (64-bit int -> float/double)
                int64_t lv = (int64_t)f[fs & ~1u].u64;
                if (fn == 0x20) fpr_set_f32(f, fd, (float)lv);
                else if (fn == 0x21) fpr_set_f64(f, fd, (double)lv);
            }
            break;
        }
        case 0x12: break; // COP2 (no-op on N64 R4300i)
        case 0x18: // daddi
        case 0x19: r[rt] = r[rs] + (gpr)(int64_t)simm; break; // daddiu
        case 0x1A: r[rt] = do_ldl(rdram, r[rt], (gpr)(int64_t)simm, r[rs]); break; // ldl
        case 0x1B: r[rt] = do_ldr(rdram, r[rt], (gpr)(int64_t)simm, r[rs]); break; // ldr
        case 0x20: r[rt] = S32((int8_t)MEM_B(simm, r[rs])); break; // lb
        case 0x21: r[rt] = S32((int16_t)MEM_H(simm, r[rs])); break; // lh
        case 0x22: r[rt] = do_lwl(rdram, r[rt], (gpr)(int64_t)simm, r[rs]); break; // lwl
        case 0x23: r[rt] = S32(MEM_W(simm, r[rs])); break; // lw
        case 0x24: r[rt] = (gpr)(uint8_t)MEM_BU(simm, r[rs]); break; // lbu
        case 0x25: r[rt] = (gpr)(uint16_t)MEM_HU(simm, r[rs]); break; // lhu
        case 0x26: r[rt] = do_lwr(rdram, r[rt], (gpr)(int64_t)simm, r[rs]); break; // lwr
        case 0x27: r[rt] = (gpr)(uint32_t)MEM_W(simm, r[rs]); break; // lwu
        case 0x28: MEM_B(simm, r[rs]) = (int8_t)r[rt]; break; // sb
        case 0x29: MEM_H(simm, r[rs]) = (int16_t)r[rt]; break; // sh
        case 0x2A: do_swl(rdram, (gpr)(int64_t)simm, r[rs], r[rt]); break; // swl
        case 0x2B: MEM_W(simm, r[rs]) = (int32_t)r[rt]; break; // sw
        case 0x2C: do_sdl(rdram, (gpr)(int64_t)simm, r[rs], r[rt]); break; // sdl
        case 0x2D: do_sdr(rdram, (gpr)(int64_t)simm, r[rs], r[rt]); break; // sdr
        case 0x2E: do_swr(rdram, (gpr)(int64_t)simm, r[rs], r[rt]); break; // swr
        case 0x2F: break; // cache
        case 0x31: fpr_u32(f, rt) = (uint32_t)MEM_W(simm, r[rs]); break; // lwc1
        case 0x35: f[rt & ~1u].u64 = load_doubleword(rdram, r[rs], (gpr)(int64_t)simm); break; // ldc1
        case 0x37: r[rt] = load_doubleword(rdram, r[rs], (gpr)(int64_t)simm); break; // ld
        case 0x39: MEM_W(simm, r[rs]) = (int32_t)fpr_u32(f, rt); break; // swc1
        case 0x3D: { // sdc1
            uint64_t v = f[rt & ~1u].u64;
            uint32_t addr = (uint32_t)(r[rs] + (gpr)(int64_t)simm);
            MEM_W(0, addr) = (int32_t)(uint32_t)(v >> 32);
            MEM_W(4, addr) = (int32_t)(uint32_t)(v & 0xFFFFFFFFu);
            break;
        }
        case 0x3F: { // sd
            uint64_t v = r[rt];
            uint32_t addr = (uint32_t)(r[rs] + (gpr)(int64_t)simm);
            MEM_W(0, addr) = (int32_t)(uint32_t)(v >> 32);
            MEM_W(4, addr) = (int32_t)(uint32_t)(v & 0xFFFFFFFFu);
            break;
        }
        default:
            fprintf(stderr, "[MIPS_EXEC] Unhandled op=0x%02X @ 0x%08X (insn=0x%08X)\n", op, pc, insn);
            break;
    }
    r[0] = 0;
}

static void spidey_mips_exec_impl(uint8_t* rdram, recomp_context* ctx, uint32_t start_pc) {
    // ultramodern's cooperative N64 thread scheduler already enforces single-core N64 execution;
    // do NOT lock a secondary OS mutex across ultramodern blocking points (avoids AB-BA deadlocks with audio/scheduler threads!).
    gpr* r = &ctx->r0;
    fpr* f = &ctx->f0;
    gpr saved_ra = r[31];
    const uint32_t entry_sp = U32(r[29]);
    r[31] = S32(kReturnSentinel);
    r[0] = 0;

    uint32_t pc = start_pc;
    int c1cs = 0;
    uint32_t steps = 0;
    constexpr uint32_t kMaxSteps = 500000000u;
    uint32_t pc_ring[16] = {};
    uint32_t insn_ring[16] = {};
    uint32_t ring_idx = 0;

    while (steps++ < kMaxSteps) {
        if (pc == kReturnSentinel) {
            r[31] = saved_ra;
            return;
        }
        if (!is_valid_code(pc)) {
            fprintf(stderr, "[MIPS_EXEC] Invalid PC=0x%08X (start=0x%08X, steps=%u, sp=0x%08X, ra=0x%08X)\n",
                pc, start_pc, steps, U32(r[29]), U32(r[31]));
            for (uint32_t k = 0; k < 16; ++k) {
                uint32_t idx = (ring_idx + k) & 15u;
                fprintf(stderr, "  hist[%02u] pc=0x%08X insn=0x%08X\n", k, pc_ring[idx], insn_ring[idx]);
            }
            fflush(stderr);
            r[31] = saved_ra;
            return;
        }

        const uint32_t insn = (uint32_t)MEM_W(0, pc);
        pc_ring[ring_idx & 15u] = pc;
        insn_ring[ring_idx & 15u] = insn;
        ring_idx++;
        const uint32_t op   = insn >> 26;
        const uint32_t rs   = (insn >> 21) & 31u;
        const uint32_t rt   = (insn >> 16) & 31u;
        const uint32_t rd   = (insn >> 11) & 31u;
        const uint32_t fn   = insn & 63u;
        const int32_t  simm = (int16_t)(insn & 0xFFFFu);

        bool is_ctrl = false;
        bool likely  = false;
        bool taken   = false;
        bool is_call = false;
        uint32_t target = pc + 8u;

        if (op == 0x00 && (fn == 0x08 || fn == 0x09)) { // jr / jalr
            is_ctrl = true;
            taken   = true;
            target  = U32(r[rs]);
            if (fn == 0x09) { // jalr
                is_call = true;
                if (rd != 0) r[rd] = S32(pc + 8u);
            }
        } else if (op == 0x02 || op == 0x03) { // j / jal
            is_ctrl = true;
            taken   = true;
            target  = ((pc + 4u) & 0xF0000000u) | ((insn & 0x03FFFFFFu) << 2);
            if (op == 0x03) {
                is_call = true;
                r[31] = S32(pc + 8u);
            }
        } else if (op == 0x01) { // REGIMM branches
            is_ctrl = true;
            target  = pc + 4u + (uint32_t)(simm << 2);
            switch (rt) {
                case 0x00: taken = S64(r[rs]) < 0; break; // bltz
                case 0x01: taken = S64(r[rs]) >= 0; break; // bgez
                case 0x02: taken = S64(r[rs]) < 0; likely = true; break; // bltzl
                case 0x03: taken = S64(r[rs]) >= 0; likely = true; break; // bgezl
                case 0x10: taken = S64(r[rs]) < 0; r[31] = S32(pc + 8u); is_call = taken; break; // bltzal
                case 0x11: taken = S64(r[rs]) >= 0; r[31] = S32(pc + 8u); is_call = taken; break; // bgezal
                case 0x12: taken = S64(r[rs]) < 0; likely = true; r[31] = S32(pc + 8u); is_call = taken; break; // bltzall
                case 0x13: taken = S64(r[rs]) >= 0; likely = true; r[31] = S32(pc + 8u); is_call = taken; break; // bgezall
                default: is_ctrl = false; break;
            }
        } else if (op == 0x04) { is_ctrl = true; target = pc + 4u + (uint32_t)(simm << 2); taken = (r[rs] == r[rt]); } // beq
        else if (op == 0x05)   { is_ctrl = true; target = pc + 4u + (uint32_t)(simm << 2); taken = (r[rs] != r[rt]); } // bne
        else if (op == 0x06)   { is_ctrl = true; target = pc + 4u + (uint32_t)(simm << 2); taken = (S64(r[rs]) <= 0); } // blez
        else if (op == 0x07)   { is_ctrl = true; target = pc + 4u + (uint32_t)(simm << 2); taken = (S64(r[rs]) > 0); } // bgtz
        else if (op == 0x14)   { is_ctrl = true; likely = true; target = pc + 4u + (uint32_t)(simm << 2); taken = (r[rs] == r[rt]); } // beql
        else if (op == 0x15)   { is_ctrl = true; likely = true; target = pc + 4u + (uint32_t)(simm << 2); taken = (r[rs] != r[rt]); } // bnel
        else if (op == 0x16)   { is_ctrl = true; likely = true; target = pc + 4u + (uint32_t)(simm << 2); taken = (S64(r[rs]) <= 0); } // blezl
        else if (op == 0x17)   { is_ctrl = true; likely = true; target = pc + 4u + (uint32_t)(simm << 2); taken = (S64(r[rs]) > 0); } // bgtzl
        else if (op == 0x11 && rs == 0x08) { // BC1
            is_ctrl = true;
            target  = pc + 4u + (uint32_t)(simm << 2);
            switch (rt & 3u) {
                case 0: taken = (c1cs == 0); break; // bc1f
                case 1: taken = (c1cs != 0); break; // bc1t
                case 2: taken = (c1cs == 0); likely = true; break; // bc1fl
                case 3: taken = (c1cs != 0); likely = true; break; // bc1tl
            }
        }

        if (!is_ctrl) {
            exec_insn(rdram, ctx, r, f, insn, pc, c1cs);
            pc += 4u;
            continue;
        }

        if (likely && !taken) {
            // Nullify delay slot
            pc += 8u;
            continue;
        }

        // Execute delay slot instruction at pc + 4
        const uint32_t delay_insn = (uint32_t)MEM_W(0, pc + 4u);
        exec_insn(rdram, ctx, r, f, delay_insn, pc + 4u, c1cs);

        if (!taken) {
            pc += 8u;
            continue;
        }

        // Taken control transfer
        if (is_call) {
            if (recomp_func_t* fn_ptr = spidey_find_static_func((int32_t)target)) {
                gpr call_ra = r[31];
                fn_ptr(rdram, ctx);
                r[31] = call_ra;
                r[0] = 0;
                pc += 8u;
            } else {
                pc = target;
            }
        } else if ((op == 0x02u || (op == 0x00u && fn == 0x08u)) && target != kReturnSentinel) {
            if (op == 0x00u && fn == 0x08u && rs == 31u && target == U32(saved_ra)) {
                // Mid-function tail entry returning via jr $ra to its C caller's saved $ra
                r[31] = saved_ra;
                return;
            }
            if (U32(r[29]) == entry_sp && target != start_pc) {
                if (recomp_func_t* fn_ptr = spidey_find_static_func((int32_t)target)) {
                    // Tail call into static recompiled C function (only when frame is unwound, never on switch jr!)
                    r[31] = saved_ra;
                    fn_ptr(rdram, ctx);
                    return;
                }
            }
            pc = target;
        } else {
            pc = target;
        }
    }

    fprintf(stderr, "[MIPS_EXEC] Step limit exceeded @ 0x%08X (start=0x%08X) a0=0x%08X a1=0x%08X v0=0x%08X v1=0x%08X t0=0x%08X t1=0x%08X ra=0x%08X\n",
        pc, start_pc, U32(r[4]), U32(r[5]), U32(r[2]), U32(r[3]), U32(r[8]), U32(r[9]), U32(r[31]));
    for (int d = -6; d <= 8; ++d) {
        uint32_t a = pc + (uint32_t)(d * 4);
        fprintf(stderr, "  %s0x%08X: 0x%08X\n", d == 0 ? "=>" : "  ", a, (uint32_t)MEM_W(0, a));
    }
    fflush(stderr);
    r[31] = saved_ra;
}

thread_local uint32_t t_spidey_mips_entry = 0;

static void spidey_mips_trampoline(uint8_t* rdram, recomp_context* ctx) {
    uint32_t entry = t_spidey_mips_entry;
    spidey_mips_exec_impl(rdram, ctx, entry);
}

} // namespace

extern "C" void spidey_mips_exec(uint8_t* rdram, recomp_context* ctx, uint32_t addr) {
    spidey_mips_exec_impl(rdram, ctx, addr);
}

extern "C" recomp_func_t* spidey_get_overlay_trampoline(uint32_t addr) {
    if (addr >= 0x80000400u && addr < 0x80800000u && (addr & 3u) == 0u) {
        t_spidey_mips_entry = addr;
        return &spidey_mips_trampoline;
    }
    return nullptr;
}
