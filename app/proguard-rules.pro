# Keep JNI native bridge class and methods
-keep class com.gunther.ps4emu.native.EmulatorBridge { *; }
-keepclasseswithmembernames class * {
    native <methods>;
}
-keep class com.gunther.ps4emu.native.Telemetry { *; }
-keep class com.gunther.ps4emu.native.HomebrewTitle { *; }
-keep class com.gunther.ps4emu.native.EmulatorSettings { *; }
