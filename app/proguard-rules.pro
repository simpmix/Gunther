# Keep JNI native bridge methods
-keepclasseswithmembernames class com.gunther.ps4emu.native.EmulatorBridge {
    native <methods>;
}
