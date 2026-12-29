#include "gunther/cpu/jit/x86_lifter.h"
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

    for (u32 n = 0; n < maxGuestInsts; ++n) {
        std::size_t avail = mem.readUpTo(curRip, buf, 15);
        if (avail == 0) {
            blk.endsWithFallback = true;
            break;
        }
        std::size_t pos = 0;
        bool rex = false, rexW = false, rexR = false, rexB = false;
        while (pos < avail && (buf[pos] == 0x66 || buf[pos] == 0xF3 || buf[pos] == 0xF2)) {
            ++pos;
        }
        if (pos < avail && buf[pos] >= 0x40 && buf[pos] <= 0x4F) {
            u8 r = buf[pos++];
            rex = true;
            rexW = (r & 0x8) != 0;
            rexR = (r & 0x4) != 0;
            rexB = (r & 0x1) != 0;
        }
        if (pos >= avail) { blk.endsWithFallback = true; break; }
        u8 op = readU8(buf, pos);
        u8 sz = rexW ? 8 : 4;
        bool handled = false;
        bool stop = false;

        if (op == 0x90) { // NOP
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
        } else if ((op == 0x89 || op == 0x8B) && pos < avail) { // MOV r, r
            u8 modrm = buf[pos];
            if (((modrm >> 6) & 3u) == 3u) {
                pos++;
                u8 r = static_cast<u8>(((modrm >> 3) & 7u) | (rexR ? 8 : 0));
                u8 rm = static_cast<u8>((modrm & 7u) | (rexB ? 8 : 0));
                u8 dst = (op == 0x89) ? rm : r;
                u8 src = (op == 0x89) ? r : rm;
                emitWriteGpr(blk, dst, emitReadGpr(blk, src, sz), sz);
                handled = true;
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
                    handled = true;
                } else if (op == 0x81 && pos + 4 <= avail) {
                    i64 simm = readI32(buf, pos);
                    ValueId lhs = emitReadGpr(blk, dstReg, sz);
                    ValueId rhs = emitConst(blk, static_cast<u64>(simm), sz);
                    emitAluAndFlags(blk, subOp, dstReg, lhs, rhs, sz);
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
                handled = true;
            }
        } else if (op == 0x0F && pos + 1 < avail) { // SSE packed FP reg-reg
            u8 op2 = readU8(buf, pos);
            u8 modrm = buf[pos];
            if (((modrm >> 6) & 3u) == 3u) {
                IrOp vop = IrOp::Nop;
                if (op2 == 0x58) vop = IrOp::VecAddF32;
                else if (op2 == 0x5C) vop = IrOp::VecSubF32;
                else if (op2 == 0x59) vop = IrOp::VecMulF32;
                else if (op2 == 0x5E) vop = IrOp::VecDivF32;
                else if (op2 == 0x5D) vop = IrOp::VecMinF32;
                else if (op2 == 0x5F) vop = IrOp::VecMaxF32;
                else if (op2 == 0x54) vop = IrOp::VecAnd;
                else if (op2 == 0x56) vop = IrOp::VecOr;
                else if (op2 == 0x57) vop = IrOp::VecXor;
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
            if (!handled && op2 >= 0x80 && op2 <= 0x8F && pos + 4 <= avail) { // Jcc rel32
                i32 disp = readI32(buf, pos);
                VAddr next = curRip + pos;
                blk.hasCondBranch = true;
                blk.takenTarget = static_cast<VAddr>(static_cast<i64>(next) + disp);
                blk.fallthroughTarget = next;
                IrInst br{};
                br.op = IrOp::BranchIf;
                br.reg = static_cast<u8>(op2 & 0xFu);
                br.imm = blk.takenTarget;
                br.flagsRead = IrFlag::All;
                blk.emit(br);
                handled = true;
                stop = true;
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
            i8 disp = static_cast<i8>(buf[pos++]);
            VAddr next = curRip + pos;
            blk.hasCondBranch = true;
            blk.takenTarget = static_cast<VAddr>(static_cast<i64>(next) + disp);
            blk.fallthroughTarget = next;
            IrInst br{};
            br.op = IrOp::BranchIf;
            br.reg = static_cast<u8>(op & 0xFu);
            br.imm = blk.takenTarget;
            br.flagsRead = IrFlag::All;
            blk.emit(br);
            handled = true;
            stop = true;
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
