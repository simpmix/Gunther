package com.gunther.ps4emu.native

object PadButton {
    const val L3 = 1 shl 1
    const val R3 = 1 shl 2
    const val OPTIONS = 1 shl 3
    const val UP = 1 shl 4
    const val RIGHT = 1 shl 5
    const val DOWN = 1 shl 6
    const val LEFT = 1 shl 7
    const val L2 = 1 shl 8
    const val R2 = 1 shl 9
    const val L1 = 1 shl 10
    const val R1 = 1 shl 11
    const val TRIANGLE = 1 shl 12
    const val CIRCLE = 1 shl 13
    const val CROSS = 1 shl 14
    const val SQUARE = 1 shl 15
    const val TOUCHPAD = 1 shl 20
}

object EmulatorBridge {
    init {
        System.loadLibrary("gunther")
    }

    external fun nativeConfigure(
        width: Int,
        height: Int,
        targetFps: Int,
        audioEnabled: Boolean,
        volume: Float,
        dataDir: String,
        userName: String
    )

    external fun nativeLoadElfBytes(data: ByteArray, displayName: String, titleId: String): String
    external fun nativeLoadElfFile(filePath: String): String
    external fun nativeLoadGameDir(dirPath: String): String
    external fun nativeLoadPkgFile(pkgPath: String, extractDir: String): String
    external fun nativeExtractFakePkg(pkgPath: String, outDir: String): String
    external fun nativeAttachSurface(surface: android.view.Surface)
    external fun nativeSurfaceChanged(surface: android.view.Surface)
    external fun nativeDetachSurface()
    external fun nativeStart()
    external fun nativePause()
    external fun nativeResume()
    external fun nativeStop()
    external fun nativeReset()
    external fun nativeStepOnce()
    external fun nativeSetButton(mask: Int, pressed: Boolean)
    external fun nativeSetSticks(lx: Int, ly: Int, rx: Int, ry: Int)
    external fun nativeSetTriggers(l2: Int, r2: Int)
    external fun nativeSetMotion(ax: Float, ay: Float, az: Float, gx: Float, gy: Float, gz: Float)
    external fun nativeSetJitEnabled(enabled: Boolean)
    external fun nativeSetResolutionScale(scale: Float)
    external fun nativeGetCapsJson(): String
    external fun nativeGetTelemetryJson(): String
    external fun nativeGetLogsText(maxLines: Int): String
    external fun nativeGetStdoutText(): String
    external fun nativeGetHleTraceText(maxLines: Int): String
    external fun nativeInspectBinaryBytes(data: ByteArray, fileName: String): String
    external fun nativeComputeNid(symbolName: String): String
    external fun nativeAnalyzeSampleGcn(): String
    external fun nativeTranslateSampleGcnToGlsl(): String
    external fun nativeCompileSampleGcnToSpirv(): String
    external fun nativeClearShaderCache()
    external fun nativeSetDeviceInfo(socModel: String, hardware: String, board: String, apiLevel: Int)
    external fun nativeStartPreload()
    external fun nativeGetPreloadStatusJson(): String
    external fun nativePrewarmGameShaders(dirOrId: String)
    external fun nativeGetMemoryMapText(): String
    external fun nativeGetVulkanInfo(): String
    external fun nativeSetFilterLinear(linear: Boolean)
    external fun nativeSaveState(path: String): String
    external fun nativeLoadState(path: String): String
    external fun nativeSetSpeed(multiplier: Float)
    external fun nativeSetRewindConfig(enabled: Boolean, intervalMs: Int)
    external fun nativeRewind(steps: Int): String
    external fun nativeGetRewindCount(): Int
    external fun nativeSetWatchdogEnabled(enabled: Boolean)
    external fun nativeSetDecodeCacheEnabled(enabled: Boolean)
    external fun nativeSetCoreAffinityMode(mode: Int)
    external fun nativeSetLowHeatPacing(enabled: Boolean)
    external fun nativeReadGuestMemoryHex(addr: Long, length: Int): String
    external fun nativeRunQuickBenchmark(): String
    external fun nativeGetArchInfo(): String
    external fun nativeComputeChecksums(data: ByteArray): String
    external fun nativeGetDiagnosticsText(): String
    external fun nativeGetProfilerJson(): String
    external fun nativeCaptureScreenshotArgb(): IntArray?
    external fun nativeClearLogs()
}
