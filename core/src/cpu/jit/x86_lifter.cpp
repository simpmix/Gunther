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

bool isSupportedAluSubOp(u8 subOp) {
    return subOp == 0 || subOp == 1 || subOp == 4 || subOp == 5 || subOp == 6 || subOp == 7;
}

ValueId emitAluAndFlagsVal(IrBlock& blk, u8 subOp, ValueId lhs, ValueId rhs, u8 sz) {
    IrOp op = IrOp::Nop;
    IrOp fop = IrOp::ComputeFlagsAdd;
    switch (subOp) {
        case 0: op = IrOp::Add; fop = IrOp::ComputeFlagsAdd; break;
        case 1: op = IrOp::Or;  fop = IrOp::ComputeFlagsLogic; break;
        case 4: op = IrOp::And; fop = IrOp::ComputeFlagsLogic; break;
        case 5: op = IrOp::Sub; fop = IrOp::ComputeFlagsSub; break;
        case 6: op = IrOp::Xor; fop = IrOp::ComputeFlagsLogic; break;
        case 7: op = IrOp::Sub; fop = IrOp::ComputeFlagsSub; break; // CMP
        default: return kInvalidValue;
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
    return res;
}

void emitAluAndFlags(IrBlock& blk, u8 subOp, u8 dstReg, ValueId lhs, ValueId rhs, u8 sz, bool forceNoWriteBack = false) {
    ValueId res = emitAluAndFlagsVal(blk, subOp, lhs, rhs, sz);
    if (res != kInvalidValue && !forceNoWriteBack && subOp != 7) {
        emitWriteGpr(blk, dstReg, res, sz);
    }
}

// Decodes a ModRM memory operand (mod = 0/1/2) including SIB [base+index*scale+disp] and [rip+disp32].
// Returns false if mod==3 or bytes are truncated. Does NOT emit IR if decoding fails!
bool decodeMemEa(const u8* buf, std::size_t avail, std::size_t& pos, VAddr curRip,
                 bool rexX, bool rexB, std::size_t immSize, IrBlock& blk, ValueId& outEa) {
    if (pos >= avail) return false;
    u8 modrm = buf[pos];
    u8 mod = (modrm >> 6) & 3u;
    u8 rmRaw = modrm & 7u;
    if (mod == 3u) return false;

    std::size_t p = pos + 1;
    bool hasBase = true;
    bool hasIndex = false;
    bool ripRel = false;
    u8 baseReg = 0;
    u8 idxReg = 0;
    u8 scale = 0;
    if (rmRaw == 4u) {
        if (p >= avail) return false;
        u8 sib = buf[p++];
        scale = static_cast<u8>((sib >> 6) & 3u);
        idxReg = static_cast<u8>(((sib >> 3) & 7u) | (rexX ? 8 : 0));
        baseReg = static_cast<u8>((sib & 7u) | (rexB ? 8 : 0));
        if (idxReg != 4u) hasIndex = true;
        if ((sib & 7u) == 5u && mod == 0u) hasBase = false;
    } else if (rmRaw == 5u && mod == 0u) {
        ripRel = true;
        hasBase = false;
    } else {
        baseReg = static_cast<u8>(rmRaw | (rexB ? 8 : 0));
    }

    i64 disp = 0;
    if (mod == 1u) {
        if (p + 1 > avail) return false;
        disp = static_cast<i8>(buf[p++]);
    } else if (mod == 2u || (mod == 0u && !hasBase)) {
        if (p + 4 > avail) return false;
        disp = readI32(buf, p);
    }

    pos = p;
    if (ripRel) {
        VAddr ea = static_cast<VAddr>(static_cast<i64>(curRip + pos + immSize) + disp);
        outEa = emitConst(blk, ea, 8);
        return true;
    }

    ValueId ea = kInvalidValue;
    if (hasBase) {
        ea = emitReadGpr(blk, baseReg, 8);
    }
    if (hasIndex) {
        ValueId idxVal = emitReadGpr(blk, idxReg, 8);
        if (scale > 0) {
            idxVal = blk.emit({IrOp::Shl, IrType::U64, kInvalidValue, idxVal, emitConst(blk, scale, 8), kInvalidValue, 0, 0, 8});
        }
        ea = (ea == kInvalidValue)
                 ? idxVal
                 : blk.emit({IrOp::Add, IrType::U64, kInvalidValue, ea, idxVal, kInvalidValue, 0, 0, 8});
    }
    if (ea == kInvalidValue) {
        outEa = emitConst(blk, static_cast<u64>(disp), 8);
    } else if (disp != 0) {
        outEa = blk.emit({IrOp::Add, IrType::U64, kInvalidValue, ea, emitConst(blk, static_cast<u64>(disp), 8), kInvalidValue, 0, 0, 8});
    } else {
        outEa = ea;
    }
    return true;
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
        bool rex = false, rexW = false, rexR = false, rexX = false, rexB = false;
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
            rexX = (r & 0x2) != 0;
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
        } else if (op == 0x99) { // CDQ / CQO (does not modify RFLAGS)
            ValueId rax = emitReadGpr(blk, RAX, sz);
            ValueId sh = emitConst(blk, sz == 8 ? 63u : 31u, sz);
            ValueId signMask = blk.emit({IrOp::Sar, sz == 8 ? IrType::U64 : IrType::U32, kInvalidValue, rax, sh, kInvalidValue, 0, 0, sz});
            emitWriteGpr(blk, RDX, signMask, sz);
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
        } else if ((op == 0xC1 && pos + 2 <= avail) || ((op == 0xD1 || op == 0xD3) && pos + 1 <= avail)) {
            // SHL/SHR/SAR/ROR r, imm8 / 1 / CL
            u8 modrm = buf[pos];
            if (((modrm >> 6) & 3u) == 3u) {
                pos++;
                u8 subOp = static_cast<u8>((modrm >> 3) & 7u);
                u8 dstReg = static_cast<u8>((modrm & 7u) | (rexB ? 8 : 0));
                IrOp sop = (subOp == 1) ? IrOp::Ror : (subOp == 4) ? IrOp::Shl : (subOp == 5) ? IrOp::Shr : (subOp == 7) ? IrOp::Sar : IrOp::Nop;
                if (sop != IrOp::Nop) {
                    ValueId lhs = emitReadGpr(blk, dstReg, sz);
                    ValueId cnt = (op == 0xC1) ? emitConst(blk, buf[pos++], sz)
                                : (op == 0xD1) ? emitConst(blk, 1u, sz)
                                               : emitReadGpr(blk, RCX, sz);
                    ValueId res = blk.emit({sop, sz == 8 ? IrType::U64 : IrType::U32, kInvalidValue, lhs, cnt, kInvalidValue, 0, 0, sz});
                    emitWriteGpr(blk, dstReg, res, sz);
                    // Shift/rotate RFLAGS side effects are not modeled yet; guard any later Jcc/CMOVcc in this block.
                    flagsStale = true;
                    handled = true;
                }
            }
        } else if (op == 0xF7 && pos < avail) { // NOT / NEG r & TEST r, imm32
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
                } else if ((subOp == 0 || subOp == 1) && pos + 5 <= avail) {
                    pos++;
                    i64 simm = readI32(buf, pos);
                    u64 immVal = (sz == 8) ? static_cast<u64>(simm) : static_cast<u32>(simm);
                    emitAluAndFlags(blk, 4 /*AND*/, dstReg, emitReadGpr(blk, dstReg, sz), emitConst(blk, immVal, sz), sz, true);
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
        } else if ((op == 0x69 || op == 0x6B) && pos < avail) { // IMUL r, r, imm32 / imm8
            const std::size_t immSz = (op == 0x6B) ? 1u : 4u;
            u8 modrm = buf[pos];
            if (((modrm >> 6) & 3u) == 3u && pos + 1u + immSz <= avail) {
                pos++;
                u8 dst = static_cast<u8>(((modrm >> 3) & 7u) | (rexR ? 8 : 0));
                u8 src = static_cast<u8>((modrm & 7u) | (rexB ? 8 : 0));
                i64 simm = (op == 0x6B) ? static_cast<i8>(buf[pos++]) : readI32(buf, pos);
                u64 immVal = (sz == 8) ? static_cast<u64>(simm) : static_cast<u32>(simm);
                ValueId res = blk.emit({IrOp::IMul, sz == 8 ? IrType::U64 : IrType::U32, kInvalidValue,
                                        emitReadGpr(blk, src, sz), emitConst(blk, immVal, sz), kInvalidValue, 0, 0, sz});
                emitWriteGpr(blk, dst, res, sz);
                // Exact IMUL CF/OF signed-overflow flags are not modeled yet; guard later Jcc/CMOVcc.
                flagsStale = true;
                handled = true;
            }
        } else if (op == 0x63 && rexW && pos < avail) { // MOVSXD r64, r/m32
            u8 modrm = buf[pos];
            u8 mod = (modrm >> 6) & 3u;
            u8 dst = static_cast<u8>(((modrm >> 3) & 7u) | (rexR ? 8 : 0));
            if (mod == 3u) {
                pos++;
                u8 src = static_cast<u8>((modrm & 7u) | (rexB ? 8 : 0));
                ValueId v = emitReadGpr(blk, src, 4);
                ValueId sext = blk.emit({IrOp::SExt, IrType::U64, kInvalidValue, v, kInvalidValue, kInvalidValue, 4, 0, 8});
                emitWriteGpr(blk, dst, sext, 8);
                handled = true;
            } else {
                ValueId ea = kInvalidValue;
                if (decodeMemEa(buf, avail, pos, curRip, rexX, rexB, 0, blk, ea)) {
                    IrInst ld{};
                    ld.op = IrOp::Load; ld.type = IrType::U32; ld.a = ea; ld.byteSize = 4;
                    ValueId v = blk.emit(ld);
                    blk.touchesMemory = true;
                    ValueId sext = blk.emit({IrOp::SExt, IrType::U64, kInvalidValue, v, kInvalidValue, kInvalidValue, 4, 0, 8});
                    emitWriteGpr(blk, dst, sext, 8);
                    handled = true;
                }
            }
        } else if (op == 0xFF && pos < avail) { // INC / DEC r
            u8 modrm = buf[pos];
            if (((modrm >> 6) & 3u) == 3u) {
                u8 subOp = static_cast<u8>((modrm >> 3) & 7u);
                u8 dstReg = static_cast<u8>((modrm & 7u) | (rexB ? 8 : 0));
                if (subOp == 0 || subOp == 1) {
                    pos++;
                    emitAluAndFlags(blk, subOp == 0 ? 0 : 5, dstReg, emitReadGpr(blk, dstReg, sz), emitConst(blk, 1, sz), sz);
                    // INC/DEC preserve CF in x86-64; ComputeFlagsAdd/Sub overwrites CF, so mark CF stale for CF-dependent Jcc/CMOVcc.
                    flagsStale = false;
                    cfStale = true;
                    handled = true;
                }
            }
        } else if ((op == 0x89 || op == 0x8B || op == 0x8D) && pos < avail) {
            // MOV r, r / MOV r, [mem] / MOV [mem], r / LEA r, [base+index*scale+disp] / [rip+disp32]
            u8 modrm = buf[pos];
            u8 mod = (modrm >> 6) & 3u;
            u8 r = static_cast<u8>(((modrm >> 3) & 7u) | (rexR ? 8 : 0));
            if (mod == 3u && op != 0x8D) {
                pos++;
                u8 rm = static_cast<u8>((modrm & 7u) | (rexB ? 8 : 0));
                u8 dst = (op == 0x89) ? rm : r;
                u8 src = (op == 0x89) ? r : rm;
                emitWriteGpr(blk, dst, emitReadGpr(blk, src, sz), sz);
                handled = true;
            } else if (mod != 3u) {
                ValueId ea = kInvalidValue;
                if (decodeMemEa(buf, avail, pos, curRip, rexX, rexB, 0, blk, ea)) {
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
        } else if ((op == 0x01 || op == 0x09 || op == 0x21 || op == 0x29 || op == 0x31 || op == 0x39 ||
                    op == 0x03 || op == 0x0B || op == 0x23 || op == 0x2B || op == 0x33 || op == 0x3B) && pos < avail) {
            // ADD/OR/AND/SUB/XOR/CMP r/m, r AND r, r/m
            u8 modrm = buf[pos];
            u8 mod = (modrm >> 6) & 3u;
            u8 subOp = static_cast<u8>((op >> 3) & 7u);
            u8 regOp = static_cast<u8>(((modrm >> 3) & 7u) | (rexR ? 8 : 0));
            bool dstIsReg = (op & 2u) != 0;
            if (mod == 3u) {
                pos++;
                u8 rmOp = static_cast<u8>((modrm & 7u) | (rexB ? 8 : 0));
                u8 dstReg = dstIsReg ? regOp : rmOp;
                u8 srcReg = dstIsReg ? rmOp : regOp;
                emitAluAndFlags(blk, subOp, dstReg, emitReadGpr(blk, dstReg, sz), emitReadGpr(blk, srcReg, sz), sz);
                flagsStale = false;
                cfStale = false;
                handled = true;
            } else {
                ValueId ea = kInvalidValue;
                if (decodeMemEa(buf, avail, pos, curRip, rexX, rexB, 0, blk, ea)) {
                    IrInst ld{};
                    ld.op = IrOp::Load; ld.type = sz == 8 ? IrType::U64 : IrType::U32; ld.a = ea; ld.byteSize = sz;
                    ValueId memVal = blk.emit(ld);
                    blk.touchesMemory = true;
                    ValueId regVal = emitReadGpr(blk, regOp, sz);
                    if (dstIsReg) {
                        emitAluAndFlags(blk, subOp, regOp, regVal, memVal, sz);
                    } else {
                        ValueId res = emitAluAndFlagsVal(blk, subOp, memVal, regVal, sz);
                        if (subOp != 7) {
                            IrInst st{};
                            st.op = IrOp::Store; st.type = IrType::Void; st.a = ea; st.b = res; st.byteSize = sz;
                            blk.emit(st);
                        }
                    }
                    flagsStale = false;
                    cfStale = false;
                    handled = true;
                }
            }
        } else if ((op == 0x81 || op == 0x83) && pos < avail) {
            // ALU r/m, imm8/imm32 (reject ADC/SBB subOp 2/3 cleanly!)
            u8 modrm = buf[pos];
            u8 mod = (modrm >> 6) & 3u;
            u8 subOp = static_cast<u8>((modrm >> 3) & 7u);
            std::size_t immSz = (op == 0x83) ? 1u : 4u;
            if (isSupportedAluSubOp(subOp)) {
                if (mod == 3u) {
                    pos++;
                    if (pos + immSz <= avail) {
                        u8 dstReg = static_cast<u8>((modrm & 7u) | (rexB ? 8 : 0));
                        i64 simm = (op == 0x83) ? static_cast<i8>(buf[pos++]) : readI32(buf, pos);
                        emitAluAndFlags(blk, subOp, dstReg, emitReadGpr(blk, dstReg, sz), emitConst(blk, static_cast<u64>(simm), sz), sz);
                        flagsStale = false;
                        cfStale = false;
                        handled = true;
                    }
                } else {
                    ValueId ea = kInvalidValue;
                    if (decodeMemEa(buf, avail, pos, curRip, rexX, rexB, immSz, blk, ea) && pos + immSz <= avail) {
                        i64 simm = (op == 0x83) ? static_cast<i8>(buf[pos++]) : readI32(buf, pos);
                        IrInst ld{};
                        ld.op = IrOp::Load; ld.type = sz == 8 ? IrType::U64 : IrType::U32; ld.a = ea; ld.byteSize = sz;
                        ValueId memVal = blk.emit(ld);
                        blk.touchesMemory = true;
                        ValueId res = emitAluAndFlagsVal(blk, subOp, memVal, emitConst(blk, static_cast<u64>(simm), sz), sz);
                        if (subOp != 7) {
                            IrInst st{};
                            st.op = IrOp::Store; st.type = IrType::Void; st.a = ea; st.b = res; st.byteSize = sz;
                            blk.emit(st);
                        }
                        flagsStale = false;
                        cfStale = false;
                        handled = true;
                    }
                }
            }
        } else if (op == 0x85 && pos < avail) { // TEST r/m, r
            u8 modrm = buf[pos];
            u8 mod = (modrm >> 6) & 3u;
            u8 r = static_cast<u8>(((modrm >> 3) & 7u) | (rexR ? 8 : 0));
            if (mod == 3u) {
                pos++;
                u8 rm = static_cast<u8>((modrm & 7u) | (rexB ? 8 : 0));
                emitAluAndFlags(blk, 4 /*AND*/, rm, emitReadGpr(blk, rm, sz), emitReadGpr(blk, r, sz), sz, true /*TEST no writeback*/);
                flagsStale = false;
                cfStale = false;
                handled = true;
            } else {
                ValueId ea = kInvalidValue;
                if (decodeMemEa(buf, avail, pos, curRip, rexX, rexB, 0, blk, ea)) {
                    IrInst ld{};
                    ld.op = IrOp::Load; ld.type = sz == 8 ? IrType::U64 : IrType::U32; ld.a = ea; ld.byteSize = sz;
                    ValueId memVal = blk.emit(ld);
                    blk.touchesMemory = true;
                    emitAluAndFlags(blk, 4 /*AND*/, r, memVal, emitReadGpr(blk, r, sz), sz, true /*TEST no writeback*/);
                    flagsStale = false;
                    cfStale = false;
                    handled = true;
                }
            }
        } else if (op == 0x0F && pos + 1 < avail) { // Two-byte opcodes
            u8 op2 = readU8(buf, pos);
            u8 modrm = buf[pos];
            if (((modrm >> 6) & 3u) == 3u) {
                const bool plainPs = (!op66 && !repF3 && !repF2);
                const bool bitwisePsPd = (!repF3 && !repF2);
                const bool packedInt66 = (op66 && !repF3 && !repF2);
                IrOp vop = IrOp::Nop;
                bool isUnary = false;
                if (op2 == 0x58 && plainPs) vop = IrOp::VecAddF32;
                else if (op2 == 0x5C && plainPs) vop = IrOp::VecSubF32;
                else if (op2 == 0x59 && plainPs) vop = IrOp::VecMulF32;
                else if (op2 == 0x5E && plainPs) vop = IrOp::VecDivF32;
                else if (op2 == 0x5D && plainPs) vop = IrOp::VecMinF32;
                else if (op2 == 0x5F && plainPs) vop = IrOp::VecMaxF32;
                else if (op2 == 0x51 && plainPs) { vop = IrOp::VecSqrtF32; isUnary = true; }
                else if (op2 == 0x52 && plainPs) { vop = IrOp::VecRsqrtF32; isUnary = true; }
                else if (op2 == 0x53 && plainPs) { vop = IrOp::VecRcpF32; isUnary = true; }
                else if (op2 == 0x54 && bitwisePsPd) vop = IrOp::VecAnd;
                else if (op2 == 0x56 && bitwisePsPd) vop = IrOp::VecOr;
                else if (op2 == 0x57 && bitwisePsPd) vop = IrOp::VecXor;
                else if (op2 == 0xFE && packedInt66) vop = IrOp::VecAddI32;
                else if (op2 == 0xFA && packedInt66) vop = IrOp::VecSubI32;
                if (vop != IrOp::Nop) {
                    pos++;
                    u8 dst = static_cast<u8>(((modrm >> 3) & 7u) | (rexR ? 8 : 0));
                    u8 src = static_cast<u8>((modrm & 7u) | (rexB ? 8 : 0));
                    IrInst ins{};
                    ins.op = vop;
                    ins.type = IrType::Void;
                    ins.reg = dst;
                    ins.imm = isUnary ? static_cast<u64>(src)
                                      : (static_cast<u64>(dst) | (static_cast<u64>(src) << 4));
                    blk.emit(ins);
                    handled = true;
                } else if (op2 == 0xC6 && plainPs && pos + 1 < avail) {
                    // SHUFPS xmm, xmm, imm8 (strictly plain PS; SHUFPD/F3/F2 rejected)
                    pos++;
                    u8 imm8 = readU8(buf, pos);
                    u8 dst = static_cast<u8>(((modrm >> 3) & 7u) | (rexR ? 8 : 0));
                    u8 src = static_cast<u8>((modrm & 7u) | (rexB ? 8 : 0));
                    IrInst ins{};
                    ins.op = IrOp::VecShuffleF32;
                    ins.type = IrType::Void;
                    ins.reg = dst;
                    ins.imm = static_cast<u64>(dst) | (static_cast<u64>(src) << 4) | (static_cast<u64>(imm8) << 8);
                    blk.emit(ins);
                    handled = true;
                } else if (bitwisePsPd && (op2 == 0x28 || op2 == 0x29 || (plainPs && (op2 == 0x10 || op2 == 0x11)) ||
                           (op66 && (op2 == 0x6F || op2 == 0x7F)))) {
                    // MOVAPS/MOVAPD/MOVUPS/MOVDQA reg-reg -> VecOr dst, src, src (ARM64 MOV Vd.16B, Vs.16B)
                    pos++;
                    u8 r = static_cast<u8>(((modrm >> 3) & 7u) | (rexR ? 8 : 0));
                    u8 rm = static_cast<u8>((modrm & 7u) | (rexB ? 8 : 0));
                    bool isLoad = (op2 == 0x28 || op2 == 0x10 || op2 == 0x6F);
                    u8 dst = isLoad ? r : rm;
                    u8 src = isLoad ? rm : r;
                    IrInst ins{};
                    ins.op = IrOp::VecOr;
                    ins.type = IrType::Void;
                    ins.reg = dst;
                    ins.imm = static_cast<u64>(src) | (static_cast<u64>(src) << 4);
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
            if (!handled && (!op66 || rexW) && !repF3 && !repF2 && (op2 == 0xBC || op2 == 0xBD) && ((modrm >> 6) & 3u) == 3u) {
                // BSF (0F BC) / BSR (0F BD) reg-reg: exact X86_64Cpu semantics (src==0 -> ZF=1 & full 64-bit dst preserved;
                // src!=0 -> ZF=0 & 32-bit zero-extended index written; CF/PF/AF/SF/OF left untouched).
                pos++;
                u8 dst = static_cast<u8>(((modrm >> 3) & 7u) | (rexR ? 8 : 0));
                u8 src = static_cast<u8>((modrm & 7u) | (rexB ? 8 : 0));
                ValueId srcVal = emitReadGpr(blk, src, sz);
                ValueId oldDst64 = emitReadGpr(blk, dst, 8);
                ValueId idx = kInvalidValue;
                if (op2 == 0xBC) {
                    idx = blk.emit({IrOp::Ctz, sz == 8 ? IrType::U64 : IrType::U32, kInvalidValue,
                                    srcVal, kInvalidValue, kInvalidValue, 0, 0, sz});
                } else {
                    ValueId lz = blk.emit({IrOp::Clz, sz == 8 ? IrType::U64 : IrType::U32, kInvalidValue,
                                           srcVal, kInvalidValue, kInvalidValue, 0, 0, sz});
                    idx = blk.emit({IrOp::Sub, sz == 8 ? IrType::U64 : IrType::U32, kInvalidValue,
                                    emitConst(blk, sz == 8 ? 63u : 31u, sz), lz, kInvalidValue, 0, 0, sz});
                }
                IrInst sel{};
                sel.op = IrOp::Select;
                sel.type = IrType::U64;
                sel.a = oldDst64;
                sel.b = idx;
                sel.c = srcVal;
                sel.imm = sz;
                sel.byteSize = 8;
                emitWriteGpr(blk, dst, blk.emit(sel), 8);
                IrInst wf{};
                wf.op = IrOp::WriteFlag;
                wf.type = IrType::Void;
                wf.a = srcVal;
                wf.reg = IrFlag::ZF;
                wf.byteSize = sz;
                wf.flagsWritten = IrFlag::ZF;
                blk.emit(wf);
                // Guard later Jcc/CMOVcc so AArch64 backend never branches on non-NZCV ZF update.
                flagsStale = true;
                handled = true;
            }
            if (!handled && (!op66 || rexW) && !repF3 && !repF2 && (op2 == 0xB6 || op2 == 0xB7)) {
                // MOVZX r, r/m8 or r/m16
                u8 mod = (modrm >> 6) & 3u;
                u8 dst = static_cast<u8>(((modrm >> 3) & 7u) | (rexR ? 8 : 0));
                u8 srcBytes = (op2 == 0xB6) ? 1u : 2u;
                if (mod == 3u) {
                    u8 src = static_cast<u8>((modrm & 7u) | (rexB ? 8 : 0));
                    if (rex || op2 == 0xB7 || src < 4 || src >= 8) {
                        pos++;
                        ValueId v = emitReadGpr(blk, src, sz);
                        ValueId zext = blk.emit({IrOp::ZExt, sz == 8 ? IrType::U64 : IrType::U32, kInvalidValue, v, kInvalidValue, kInvalidValue, srcBytes, 0, sz});
                        emitWriteGpr(blk, dst, zext, sz);
                        handled = true;
                    }
                } else {
                    ValueId ea = kInvalidValue;
                    if (decodeMemEa(buf, avail, pos, curRip, rexX, rexB, 0, blk, ea)) {
                        IrInst ld{};
                        ld.op = IrOp::Load; ld.type = IrType::U32; ld.a = ea; ld.byteSize = srcBytes;
                        ValueId v = blk.emit(ld);
                        blk.touchesMemory = true;
                        ValueId zext = blk.emit({IrOp::ZExt, sz == 8 ? IrType::U64 : IrType::U32, kInvalidValue, v, kInvalidValue, kInvalidValue, srcBytes, 0, sz});
                        emitWriteGpr(blk, dst, zext, sz);
                        handled = true;
                    }
                }
            }
            if (!handled && (!op66 || rexW) && !repF3 && !repF2 && (op2 == 0xBE || op2 == 0xBF)) {
                // MOVSX r, r/m8 or r/m16
                u8 mod = (modrm >> 6) & 3u;
                u8 dst = static_cast<u8>(((modrm >> 3) & 7u) | (rexR ? 8 : 0));
                u8 srcBytes = (op2 == 0xBE) ? 1u : 2u;
                if (mod == 3u) {
                    u8 src = static_cast<u8>((modrm & 7u) | (rexB ? 8 : 0));
                    if (rex || op2 == 0xBF || src < 4 || src >= 8) {
                        pos++;
                        ValueId v = emitReadGpr(blk, src, sz);
                        ValueId sext = blk.emit({IrOp::SExt, sz == 8 ? IrType::U64 : IrType::U32, kInvalidValue, v, kInvalidValue, kInvalidValue, srcBytes, 0, sz});
                        emitWriteGpr(blk, dst, sext, sz);
                        handled = true;
                    }
                } else {
                    ValueId ea = kInvalidValue;
                    if (decodeMemEa(buf, avail, pos, curRip, rexX, rexB, 0, blk, ea)) {
                        IrInst ld{};
                        ld.op = IrOp::Load; ld.type = IrType::U32; ld.a = ea; ld.byteSize = srcBytes;
                        ValueId v = blk.emit(ld);
                        blk.touchesMemory = true;
                        ValueId sext = blk.emit({IrOp::SExt, sz == 8 ? IrType::U64 : IrType::U32, kInvalidValue, v, kInvalidValue, kInvalidValue, srcBytes, 0, sz});
                        emitWriteGpr(blk, dst, sext, sz);
                        handled = true;
                    }
                }
            }
            if (!handled && (!op66 || rexW) && !repF3 && !repF2 && op2 >= 0x40 && op2 <= 0x4F && ((modrm >> 6) & 3u) == 3u) {
                // CMOVcc r, r (Intel SDM Vol. 2A: 32-bit CMOVcc zero-extends upper 32 bits even when false)
                u8 cc = static_cast<u8>(op2 & 0xFu);
                const bool usesCf = (cc == 0x2u || cc == 0x3u || cc == 0x6u || cc == 0x7u);
                if (cc != 0xAu && cc != 0xBu && !flagsStale && !(cfStale && usesCf)) {
                    pos++;
                    u8 dst = static_cast<u8>(((modrm >> 3) & 7u) | (rexR ? 8 : 0));
                    u8 src = static_cast<u8>((modrm & 7u) | (rexB ? 8 : 0));
                    ValueId trueVal = emitReadGpr(blk, src, sz);
                    ValueId falseVal = emitReadGpr(blk, dst, sz);
                    IrInst sel{};
                    sel.op = IrOp::Select;
                    sel.type = (sz == 8) ? IrType::U64 : IrType::U32;
                    sel.a = trueVal;
                    sel.b = falseVal;
                    sel.reg = cc;
                    sel.byteSize = sz;
                    sel.flagsRead = IrFlag::All;
                    emitWriteGpr(blk, dst, blk.emit(sel), sz);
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
