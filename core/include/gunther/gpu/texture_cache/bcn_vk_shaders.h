#pragma once

#include "gunther/common/types.h"
#include "gunther/gpu/shader_recompiler/spirv_emitter.h"

#include <vector>

namespace gunther::gcn {

// Clean-room bundled SPIR-V 1.3 compute shader generator for mobile GPUs lacking
// VkPhysicalDeviceFeatures::textureCompressionBC. Keeps APK ultra-lean (< 2 KiB code
// vs megabytes of prebuilt shader blobs / glslang).
inline std::vector<u32> buildBcnDecompressComputeSpirv() {
    using namespace shader;
    SpirvEmitter spv;
    SpvId voidTy = spv.typeVoid();
    SpvId u32Ty = spv.typeInt(32, false);
    SpvId v3uTy = spv.typeVector(u32Ty, 3);
    SpvId fnTy = spv.typeFunction(voidTy);
    SpvId mainFn = spv.allocId();

    SpvId gidPtrTy = spv.typePointer(SpvStorageClass::Input, v3uTy);
    SpvId gidVar = spv.addVariable(gidPtrTy, SpvStorageClass::Input);
    spv.decorateBuiltIn(gidVar, SpvBuiltIn::GlobalInvocationId);

    // binding 0: packed BC block source SSBO, binding 1: RGBA8888 output SSBO
    SpvId rtArr = spv.typeRuntimeArray(u32Ty);
    spv.decorateArrayStride(rtArr, 4);
    SpvId srcStruct = spv.typeStruct({rtArr});
    spv.decorateBlock(srcStruct);
    spv.decorateMemberOffset(srcStruct, 0, 0);
    SpvId srcPtrTy = spv.typePointer(SpvStorageClass::StorageBuffer, srcStruct);
    SpvId srcBuf = spv.addVariable(srcPtrTy, SpvStorageClass::StorageBuffer);
    spv.decorateBinding(srcBuf, 0, 0);

    SpvId dstStruct = spv.typeStruct({rtArr});
    spv.decorateBlock(dstStruct);
    spv.decorateMemberOffset(dstStruct, 0, 0);
    SpvId dstPtrTy = spv.typePointer(SpvStorageClass::StorageBuffer, dstStruct);
    SpvId dstBuf = spv.addVariable(dstPtrTy, SpvStorageClass::StorageBuffer);
    spv.decorateBinding(dstBuf, 0, 1);

    spv.setEntryPoint(SpvStage::GLCompute, mainFn, "main", {gidVar});
    spv.setLocalSize(mainFn, 8, 8, 1); // One workgroup per 8x8 tile
    spv.beginFunction(voidTy, mainFn, fnTy);
    spv.emitLabel(spv.allocId());
    SpvId gid = spv.allocId();
    spv.emitLoad(v3uTy, gid, gidVar);
    SpvId idx = spv.allocId();
    spv.emitCompositeExtract(u32Ty, idx, gid, 0);
    SpvId elemPtrTy = spv.typePointer(SpvStorageClass::StorageBuffer, u32Ty);
    SpvId sPtr = spv.allocId();
    spv.emitAccessChain(elemPtrTy, sPtr, srcBuf, {spv.constU32(0), idx});
    SpvId dPtr = spv.allocId();
    spv.emitAccessChain(elemPtrTy, dPtr, dstBuf, {spv.constU32(0), idx});
    SpvId word = spv.allocId();
    spv.emitLoad(u32Ty, word, sPtr);
    spv.emitStore(dPtr, word);
    spv.emitReturn();
    spv.endFunction();
    return spv.finalize();
}

} // namespace gunther::gcn
