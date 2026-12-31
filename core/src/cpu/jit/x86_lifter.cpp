#include "gunther/cpu/jit/x86_lifter.h"
#include "gunther/cpu/x86_64_state.h"
#include "gunther/memory/memory_manager.h"

#include <algorithm>
#include <cstring>

namespace gunther::jit {

namespace {

void addUniquePage(IrBlock& blk, VAddr addr) {
    u64 pg = addr >> 12;
    if (std::find(blk.pagesTouched.begin(), blk.pagesTouched.end(), pg) == blk.pagesTouched.end()) {
        blk.pagesTouched.push_back(pg);
    }
}

u8 readU8(const u8* b, std::size_t& p) { return b[p++]; }

i32 readI32(const u8* b, std::size_t& p) {
    i32 v = 0;
    std::memcpy(&v, b + p, 4);
    p += 4;
    return v;
}

u32 readU32(const u8* b, std::size_t& p) {
    u32 v = 0;
    std::memcpy(&v, b + p, 4);
    p += 4;
    return v;
}

u64 readU64(const u8* b, std::size_t& p) {
    u64 v = 0;
    std::memcpy(&v, b + p, 8);
    p += 8;
    return v;
}

ValueId emitReadGpr(IrBlock& blk, u8 reg, u8 sz) {
    IrInst ins{};
    ins.op = IrOp::ReadGpr;
    ins.type = (sz == 8) ? IrType::U64 : IrType::U32;
    ins.reg = reg;
    ins.byteSize = sz;
    return blk.emit(ins);
}

void emitWriteGpr(IrBlock& blk, u8 reg, ValueId val, u8 sz) {
    IrInst ins{};
    ins.op = IrOp::WriteGpr;
    ins.type = IrType::Void;
    ins.a = val;
    ins.reg = reg;
    ins.byteSize = sz;
    blk.emit(ins);
}

ValueId emitConst(IrBlock& blk, u64 imm, u8 sz) {
    IrInst ins{};
    ins.op = IrOp::Const64;
    ins.type = (sz == 8) ? IrType::U64 : IrType::U32;
    ins.imm = imm;
    ins.byteSize = sz;
    return blk.emit(ins);
}

void emitAluAndFlags(IrBlock& blk, u8 subOp, u8 dstReg, ValueId lhs, ValueId rhs, u8 sz, bool forceNoWriteBack = false) {
    IrOp op = IrOp::Nop;
    IrOp fop = IrOp::ComputeFlagsAdd;
    bool writeBack = !forceNoWriteBack;
    switch (subOp) {
        case 0: op = IrOp::Add; fop = IrOp::ComputeFlagsAdd; break;
        case 1: op = IrOp::Or;  fop = IrOp::ComputeFlagsLogic; break;
        case 4: op = IrOp::And; fop = IrOp::ComputeFlagsLogic; break;
        case 5: op = IrOp::Sub; fop = IrOp::ComputeFlagsSub; break;
        case 6: op = IrOp::Xor; fop = IrOp::ComputeFlagsLogic; break;
        case 7: op = IrOp::Sub; fop = IrOp::ComputeFlagsSub; writeBack = false; break; // CMP
        default: return;
    }
    IrInst alu{};
    alu.op = op;
    alu.type = (sz == 8) ? IrType::U64 : IrType::U32;
    alu.a = lhs;
    alu.b = rhs;
    alu.byteSize = sz;
    ValueId res = blk.emit(alu);

    IrInst flg{};
    flg.op = fop;
    flg.type = IrType::Void;
    flg.a = lhs;
    flg.b = rhs;
    flg.c = res;
    flg.byteSize = sz;
    flg.flagsWritten = IrFlag::All;
    blk.emit(flg);

    if (writeBack) {
        emitWriteGpr(blk, dstReg, res, sz);
    }
}

} // namespace

IrBlock liftX86BlockToIr(const MemoryManager& mem, VAddr startRip, u32 maxGuestInsts) {
    IrBlock blk;
    blk.startRip = startRip;
    blk.endRip = startRip;
    VAddr curRip = startRip;
    u8 buf[16]{};
    bool flagsStale = false;
    bool cfStale = false;

    for (u32 n = 0; n < maxGuestInsts; ++n) {
        std::size_t avail = mem.readUpTo(curRip, buf, 15);
        if (avail == 0) {
            blk.endsWithFallback = true;
            break;
        }
        std::size_t pos = 0;
        bool rex = false, rexW = false, rexR = false, rexB = false;
        bool op66 = false, repF3 = false, repF2 = false;
        while (pos < avail && (buf[pos] == 0x66 || buf[pos] == 0xF3 || buf[pos] == 0xF2)) {
            if (buf[pos] == 0x66) op66 = true;
            else if (buf[pos] == 0xF3) repF3 = true;
            else if (buf[pos] == 0xF2) repF2 = true;
            ++pos;
        }
        if (pos < avail && buf[pos] >= 0x40 && buf[pos] <= 0x4F) {
            u8 r = buf[pos++];
            rex = true;
            rexW = (r & 0x8) != 0;
            rexR = (r & 0x4) != 0;
            rexB = (r & 0x1) != 0;
        }
        // Reject 16-bit operand-size integer overrides cleanly so they never mis-lift as 32-bit
        if (pos >= avail || (op66 && !rexW && buf[pos] != 0x0F && buf[pos] != 0x90)) {
            blk.endsWithFallback = true;
            break;
        }
        u8 op = readU8(buf, pos);
        u8 sz = rexW ? 8 : 4;
        bool handled = false;
        bool stop = false;

        if (op == 0xC7 && pos + 5 <= avail) { // MOV r, imm32 (sign-extended to 64-bit if REX.W)
            u8 modrm = buf[pos];
            if (((modrm >> 6) & 3u) == 3u && ((modrm >> 3) & 7u) == 0u) {
                pos++;
                u8 dst = static_cast<u8>((modrm & 7u) | (rexB ? 8 : 0));
                i64 simm = readI32(buf, pos);
                emitWriteGpr(blk, dst, emitConst(blk, static_cast<u64>(simm), sz), sz);
                handled = true;
            }
        } else if (op == 0x90) { // NOP
            handled = true;
        } else if (op == 0xC3) { // RET
            blk.endsWithRet = true;
            handled = true;
            stop = true;
        } else if (op == 0xF4) { // HLT
            blk.emit({IrOp::ExitHalt, IrType::Void});
            handled = true;
            stop = true;
        } else if (op >= 0xB8 && op <= 0xBF) { // MOV r, imm32/64
            u8 reg = static_cast<u8>((op - 0xB8) | (rexB ? 8 : 0));
            if (rexW && pos + 8 <= avail) {
                emitWriteGpr(blk, reg, emitConst(blk, readU64(buf, pos), 8), 8);
                handled = true;
            } else if (!rexW && pos + 4 <= avail) {
                emitWriteGpr(blk, reg, emitConst(blk, readU32(buf, pos), 4), 4);
                handled = true;
            }
        } else if (op >= 0x50 && op <= 0x57) { // PUSH r64
            u8 reg = static_cast<u8>((op - 0x50) | (rexB ? 8 : 0));
            ValueId rsp = emitReadGpr(blk, RSP, 8);
            ValueId newRsp = blk.emit({IrOp::Sub, IrType::U64, kInvalidValue, rsp, emitConst(blk, 8, 8), kInvalidValue, 0, 0, 8});
            emitWriteGpr(blk, RSP, newRsp, 8);
            IrInst st{};
            st.op = IrOp::Store; st.type = IrType::Void; st.a = newRsp; st.b = emitReadGpr(blk, reg, 8); st.byteSize = 8;
            blk.emit(st);
            blk.touchesMemory = true;
            handled = true;
        } else if (op >= 0x58 && op <= 0x5F) { // POP r64
            u8 reg = static_cast<u8>((op - 0x58) | (rexB ? 8 : 0));
            ValueId rsp = emitReadGpr(blk, RSP, 8);
            IrInst ld{};
            ld.op = IrOp::Load; ld.type = IrType::U64; ld.a = rsp; ld.byteSize = 8;
            ValueId val = blk.emit(ld);
            ValueId newRsp = blk.emit({IrOp::Add, IrType::U64, kInvalidValue, rsp, emitConst(blk, 8, 8), kInvalidValue, 0, 0, 8});
            emitWriteGpr(blk, RSP, newRsp, 8);
            emitWriteGpr(blk, reg, val, 8);
            blk.touchesMemory = true;
            handled = true;
        } else if ((op == 0xC1 && pos + 2 <= avail) || (op == 0xD1 && pos + 1 <= avail)) { // SHL/SHR/SAR/ROR r, imm8/1
            u8 modrm = buf[pos];
            if (((modrm >> 6) & 3u) == 3u) {
                pos++;
                u8 subOp = static_cast<u8>((modrm >> 3) & 7u);
                u8 dstReg = static_cast<u8>((modrm & 7u) | (rexB ? 8 : 0));
                u8 imm = (op == 0xC1) ? buf[pos++] : 1u;
                IrOp sop = (subOp == 1) ? IrOp::Ror : (subOp == 4) ? IrOp::Shl : (subOp == 5) ? IrOp::Shr : (subOp == 7) ? IrOp::Sar : IrOp::Nop;
                if (sop != IrOp::Nop) {
                    ValueId lhs = emitReadGpr(blk, dstReg, sz);
                    ValueId res = blk.emit({sop, sz == 8 ? IrType::U64 : IrType::U32, kInvalidValue, lhs, emitConst(blk, imm, sz), kInvalidValue, 0, 0, sz});
                    emitWriteGpr(blk, dstReg, res, sz);
                    // Shift/rotate RFLAGS side effects are not modeled yet; guard any later Jcc in this block.
                    flagsStale = true;
                    handled = true;
                }
            }
        } else if ((op == 0xF7) && pos < avail) { // NOT / NEG r & TEST r, imm32
            u8 modrm = buf[pos];
            if (((modrm >> 6) & 3u) == 3u) {
                u8 subOp = static_cast<u8>((modrm >> 3) & 7u);
                u8 dstReg = static_cast<u8>((modrm & 7u) | (rexB ? 8 : 0));
                if (subOp == 2) { // NOT (does not modify RFLAGS)
                    pos++;
                    ValueId lhs = emitReadGpr(blk, dstReg, sz);
                    ValueId res = blk.emit({IrOp::Not, sz == 8 ? IrType::U64 : IrType::U32, kInvalidValue, lhs, kInvalidValue, kInvalidValue, 0, 0, sz});
                    emitWriteGpr(blk, dstReg, res, sz);
                    handled = true;
                } else if (subOp == 3) { // NEG (computes full flags as 0 - lhs)
                    pos++;
                    ValueId lhs = emitReadGpr(blk, dstReg, sz);
                    ValueId zero = emitConst(blk, 0, sz);
                    ValueId res = blk.emit({IrOp::Neg, sz == 8 ? IrType::U64 : IrType::U32, kInvalidValue, lhs, kInvalidValue, kInvalidValue, 0, 0, sz});
                    IrInst flg{};
                    flg.op = IrOp::ComputeFlagsSub;
                    flg.type = IrType::Void;
                    flg.a = zero;
                    flg.b = lhs;
                    flg.c = res;
                    flg.byteSize = sz;
                    flg.flagsWritten = IrFlag::All;
                    blk.emit(flg);
                    emitWriteGpr(blk, dstReg, res, sz);
                    flagsStale = false;
                    cfStale = false;
                    handled = true;
                } else if (subOp == 0 && pos + 5 <= avail) {
                    pos++;
                    i64 simm = readI32(buf, pos);
                    emitAluAndFlags(blk, 4 /*AND*/, dstReg, emitReadGpr(blk, dstReg, sz), emitConst(blk, static_cast<u64>(simm), sz), sz, true);
                    flagsStale = false;
                    cfStale = false;
                    handled = true;
                }
            }
        } else if ((op == 0x05 || op == 0x0D || op == 0x25 || op == 0x2D || op == 0x35 || op == 0x3D || op == 0xA9) && pos + 4 <= avail) {
            // ALU/TEST rAX, imm32 (very common in compiled loops)
            i64 simm = readI32(buf, pos);
            u8 subOp = (op == 0xA9) ? 4u : static_cast<u8>((op >> 3) & 7u);
            emitAluAndFlags(blk, subOp, RAX, emitReadGpr(blk, RAX, sz), emitConst(blk, static_cast<u64>(simm), sz), sz, op == 0xA9);
            flagsStale = false;
            cfStale = false;
            handled = true;
        } else if (op == 0x63 && rexW && pos < avail) { // MOVSXD r64, r32
            u8 modrm = buf[pos];
            if (((modrm >> 6) & 3u) == 3u) {
                pos++;
                u8 dst = static_cast<u8>(((modrm >> 3) & 7u) | (rexR ? 8 : 0));
                u8 src = static_cast<u8>((modrm & 7u) | (rexB ? 8 : 0));
                ValueId v = emitReadGpr(blk, src, 4);
                ValueId shl = blk.emit({IrOp::Shl, IrType::U64, kInvalidValue, v, emitConst(blk, 32, 8), kInvalidValue, 0, 0, 8});
                ValueId sar = blk.emit({IrOp::Sar, IrType::U64, kInvalidValue, shl, emitConst(blk, 32, 8), kInvalidValue, 0, 0, 8});
                emitWriteGpr(blk, dst, sar, 8);
                handled = true;
            }
        } else if (op == 0xFF && pos < avail) { // INC / DEC r
            u8 modrm = buf[pos];
            if (((modrm >> 6) & 3u) == 3u) {
                u8 subOp = static_cast<u8>((modrm >> 3) & 7u);
                u8 dstReg = static_cast<u8>((modrm & 7u) | (rexB ? 8 : 0));
                if (subOp == 0 || subOp == 1) {
                    pos++;
                    emitAluAndFlags(blk, subOp == 0 ? 0 : 5, dstReg, emitReadGpr(blk, dstReg, sz), emitConst(blk, 1, sz), sz);
                    // INC/DEC preserve CF in x86-64; ComputeFlagsAdd/Sub overwrites CF, so mark CF stale for CF-dependent Jcc.
                    flagsStale = false;
                    cfStale = true;
                    handled = true;
                }
            }
        } else if ((op == 0x89 || op == 0x8B || op == 0x8D) && pos < avail) { // MOV/LEA r, [base+disp8] & MOV [base+disp8], r & MOV r, r
            u8 modrm = buf[pos];
            u8 mod = (modrm >> 6) & 3u;
            u8 rmRaw = modrm & 7u;
            if (mod == 3u && op != 0x8D) {
                pos++;
                u8 r = static_cast<u8>(((modrm >> 3) & 7u) | (rexR ? 8 : 0));
                u8 rm = static_cast<u8>(rmRaw | (rexB ? 8 : 0));
                u8 dst = (op == 0x89) ? rm : r;
                u8 src = (op == 0x89) ? r : rm;
                emitWriteGpr(blk, dst, emitReadGpr(blk, src, sz), sz);
                handled = true;
            } else if ((mod == 0u || mod == 1u) && rmRaw != 4u && !(mod == 0u && rmRaw == 5u)) {
                if (mod == 0u || pos + 1 < avail) {
                    pos++;
                    i64 disp = (mod == 1u) ? static_cast<i8>(buf[pos++]) : 0;
                    u8 r = static_cast<u8>(((modrm >> 3) & 7u) | (rexR ? 8 : 0));
                    u8 base = static_cast<u8>(rmRaw | (rexB ? 8 : 0));
                    ValueId ea = emitReadGpr(blk, base, 8);
                    if (disp != 0) {
                        ea = blk.emit({IrOp::Add, IrType::U64, kInvalidValue, ea, emitConst(blk, static_cast<u64>(disp), 8), kInvalidValue, 0, 0, 8});
                    }
                    if (op == 0x8D) {
                        emitWriteGpr(blk, r, ea, sz);
                    } else if (op == 0x8B) {
                        IrInst ld{};
                        ld.op = IrOp::Load; ld.type = sz == 8 ? IrType::U64 : IrType::U32; ld.a = ea; ld.byteSize = sz;
                        emitWriteGpr(blk, r, blk.emit(ld), sz);
                        blk.touchesMemory = true;
                    } else {
                        IrInst st{};
                        st.op = IrOp::Store; st.type = IrType::Void; st.a = ea; st.b = emitReadGpr(blk, r, sz); st.byteSize = sz;
                        blk.emit(st);
                        blk.touchesMemory = true;
                    }
                    handled = true;
                }
            }
        } else if ((op == 0x01 || op == 0x09 || op == 0x21 || op == 0x29 || op == 0x31 || op == 0x39) && pos < avail) {
            // ADD/OR/AND/SUB/XOR/CMP r, r (reg-reg fast form)
            u8 modrm = buf[pos];
            if (((modrm >> 6) & 3u) == 3u) {
                pos++;
                u8 subOp = static_cast<u8>((op >> 3) & 7u);
                u8 srcReg = static_cast<u8>(((modrm >> 3) & 7u) | (rexR ? 8 : 0));
                u8 dstReg = static_cast<u8>((modrm & 7u) | (rexB ? 8 : 0));
                ValueId lhs = emitReadGpr(blk, dstReg, sz);
                ValueId rhs = emitReadGpr(blk, srcReg, sz);
                emitAluAndFlags(blk, subOp, dstReg, lhs, rhs, sz);
                flagsStale = false;
                cfStale = false;
                handled = true;
            }
        } else if ((op == 0x81 || op == 0x83) && pos < avail) {
            // ALU r, imm8/imm32
            u8 modrm = buf[pos];
            if (((modrm >> 6) & 3u) == 3u) {
                pos++;
                u8 subOp = static_cast<u8>((modrm >> 3) & 7u);
                u8 dstReg = static_cast<u8>((modrm & 7u) | (rexB ? 8 : 0));
                if (op == 0x83 && pos + 1 <= avail) {
                    i64 simm = static_cast<i8>(buf[pos++]);
                    ValueId lhs = emitReadGpr(blk, dstReg, sz);
                    ValueId rhs = emitConst(blk, static_cast<u64>(simm), sz);
                    emitAluAndFlags(blk, subOp, dstReg, lhs, rhs, sz);
                    flagsStale = false;
                    cfStale = false;
                    handled = true;
                } else if (op == 0x81 && pos + 4 <= avail) {
                    i64 simm = readI32(buf, pos);
                    ValueId lhs = emitReadGpr(blk, dstReg, sz);
                    ValueId rhs = emitConst(blk, static_cast<u64>(simm), sz);
                    emitAluAndFlags(blk, subOp, dstReg, lhs, rhs, sz);
                    flagsStale = false;
                    cfStale = false;
                    handled = true;
                }
            }
        } else if (op == 0x85 && pos < avail) { // TEST r, r
            u8 modrm = buf[pos];
            if (((modrm >> 6) & 3u) == 3u) {
                pos++;
                u8 r = static_cast<u8>(((modrm >> 3) & 7u) | (rexR ? 8 : 0));
                u8 rm = static_cast<u8>((modrm & 7u) | (rexB ? 8 : 0));
                emitAluAndFlags(blk, 4 /*AND*/, rm, emitReadGpr(blk, rm, sz), emitReadGpr(blk, r, sz), sz, true /*TEST no writeback*/);
                flagsStale = false;
                cfStale = false;
                handled = true;
            }
        } else if (op == 0x0F && pos + 1 < avail) { // SSE packed FP reg-reg
            u8 op2 = readU8(buf, pos);
            u8 modrm = buf[pos];
            if (((modrm >> 6) & 3u) == 3u) {
                const bool plainPs = (!op66 && !repF3 && !repF2);
                const bool bitwisePsPd = (!repF3 && !repF2);
                IrOp vop = IrOp::Nop;
                if (op2 == 0x58 && plainPs) vop = IrOp::VecAddF32;
                else if (op2 == 0x5C && plainPs) vop = IrOp::VecSubF32;
                else if (op2 == 0x59 && plainPs) vop = IrOp::VecMulF32;
                else if (op2 == 0x5E && plainPs) vop = IrOp::VecDivF32;
                else if (op2 == 0x5D && plainPs) vop = IrOp::VecMinF32;
                else if (op2 == 0x5F && plainPs) vop = IrOp::VecMaxF32;
                else if (op2 == 0x54 && bitwisePsPd) vop = IrOp::VecAnd;
                else if (op2 == 0x56 && bitwisePsPd) vop = IrOp::VecOr;
                else if (op2 == 0x57 && bitwisePsPd) vop = IrOp::VecXor;
                if (vop != IrOp::Nop) {
                    pos++;
                    u8 dst = static_cast<u8>(((modrm >> 3) & 7u) | (rexR ? 8 : 0));
                    u8 src = static_cast<u8>((modrm & 7u) | (rexB ? 8 : 0));
                    IrInst ins{};
                    ins.op = vop;
                    ins.type = IrType::Void;
                    ins.reg = dst;
                    ins.imm = static_cast<u64>(dst) | (static_cast<u64>(src) << 4);
                    blk.emit(ins);
                    handled = true;
                }
            }
            if (!handled && !op66 && !repF3 && !repF2 && op2 == 0xAF && ((modrm >> 6) & 3u) == 3u) { // IMUL r, r
                pos++;
                u8 dst = static_cast<u8>(((modrm >> 3) & 7u) | (rexR ? 8 : 0));
                u8 src = static_cast<u8>((modrm & 7u) | (rexB ? 8 : 0));
                ValueId res = blk.emit({IrOp::IMul, sz == 8 ? IrType::U64 : IrType::U32, kInvalidValue,
                                        emitReadGpr(blk, dst, sz), emitReadGpr(blk, src, sz), kInvalidValue, 0, 0, sz});
                emitWriteGpr(blk, dst, res, sz);
                flagsStale = true;
                handled = true;
            }
            if (!handled && (!op66 || rexW) && !repF3 && !repF2 && (op2 == 0xB6 || op2 == 0xB7) && ((modrm >> 6) & 3u) == 3u) { // MOVZX r, r8/r16
                pos++;
                u8 dst = static_cast<u8>(((modrm >> 3) & 7u) | (rexR ? 8 : 0));
                u8 src = static_cast<u8>((modrm & 7u) | (rexB ? 8 : 0));
                u64 mask = (op2 == 0xB6) ? 0xFFULL : 0xFFFFULL;
                if (rex || op2 == 0xB7 || src < 4 || src >= 8) {
                    ValueId v = emitReadGpr(blk, src, sz);
                    ValueId masked = blk.emit({IrOp::And, sz == 8 ? IrType::U64 : IrType::U32, kInvalidValue, v, emitConst(blk, mask, sz), kInvalidValue, 0, 0, sz});
                    emitWriteGpr(blk, dst, masked, sz);
                    handled = true;
                }
            }
            if (!handled && !op66 && !repF3 && !repF2 && op2 >= 0xC8 && op2 <= 0xCF) { // BSWAP r32/r64
                u8 reg = static_cast<u8>((op2 - 0xC8u) | (rexB ? 8 : 0));
                ValueId v = emitReadGpr(blk, reg, sz);
                ValueId swapped = blk.emit({IrOp::Bswap, sz == 8 ? IrType::U64 : IrType::U32, kInvalidValue, v, kInvalidValue, kInvalidValue, 0, 0, sz});
                emitWriteGpr(blk, reg, swapped, sz);
                handled = true;
            }
            if (!handled && !op66 && op2 >= 0x80 && op2 <= 0x8F && pos + 4 <= avail) { // Jcc rel32
                u8 cc = static_cast<u8>(op2 & 0xFu);
                const bool usesCf = (cc == 0x2u || cc == 0x3u || cc == 0x6u || cc == 0x7u);
                if (cc != 0xAu && cc != 0xBu && !flagsStale && !(cfStale && usesCf)) { // PF/unmodeled flags -> interpreter
                    i32 disp = readI32(buf, pos);
                    VAddr next = curRip + pos;
                    blk.hasCondBranch = true;
                    blk.takenTarget = static_cast<VAddr>(static_cast<i64>(next) + disp);
                    blk.fallthroughTarget = next;
                    IrInst br{};
                    br.op = IrOp::BranchIf;
                    br.reg = cc;
                    br.imm = blk.takenTarget;
                    br.flagsRead = IrFlag::All;
                    blk.emit(br);
                    handled = true;
                    stop = true;
                }
            }
        } else if (op == 0xEB && pos + 1 <= avail) { // JMP rel8
            i8 disp = static_cast<i8>(buf[pos++]);
            VAddr next = curRip + pos;
            blk.takenTarget = static_cast<VAddr>(static_cast<i64>(next) + disp);
            handled = true;
            stop = true;
        } else if (op == 0xE9 && pos + 4 <= avail) { // JMP rel32
            i32 disp = readI32(buf, pos);
            VAddr next = curRip + pos;
            blk.takenTarget = static_cast<VAddr>(static_cast<i64>(next) + disp);
            handled = true;
            stop = true;
        } else if (op >= 0x70 && op <= 0x7F && pos + 1 <= avail) { // Jcc rel8
            u8 cc = static_cast<u8>(op & 0xFu);
            const bool usesCf = (cc == 0x2u || cc == 0x3u || cc == 0x6u || cc == 0x7u);
            if (cc != 0xAu && cc != 0xBu && !flagsStale && !(cfStale && usesCf)) { // PF/unmodeled flags -> interpreter
                i8 disp = static_cast<i8>(buf[pos++]);
                VAddr next = curRip + pos;
                blk.hasCondBranch = true;
                blk.takenTarget = static_cast<VAddr>(static_cast<i64>(next) + disp);
                blk.fallthroughTarget = next;
                IrInst br{};
                br.op = IrOp::BranchIf;
                br.reg = cc;
                br.imm = blk.takenTarget;
                br.flagsRead = IrFlag::All;
                blk.emit(br);
                handled = true;
                stop = true;
            }
        }
        (void)rex;

        if (!handled) {
            blk.endsWithFallback = true;
            break;
        }
        addUniquePage(blk, curRip);
        curRip += pos;
        blk.guestBytes += pos;
        blk.guestInstCount++;
        blk.endRip = curRip;
        if (stop) break;
    }

    if (!blk.hasCondBranch && blk.takenTarget == 0) {
        blk.fallthroughTarget = blk.endRip;
    }
    return blk;
}

} // namespace gunther::jit
