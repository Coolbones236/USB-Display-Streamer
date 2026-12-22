# Keep wire protocol, HELLO handshake, packet parsers, and MediaCodec/UI entry points
# safe from R8/ProGuard stripping or obfuscation in release builds.
-keepattributes SourceFile,LineNumberTable,*Annotation*,Signature,InnerClasses,EnclosingMethod

-keep class com.obinyxlabs.usbdisplay.Protocol { *; }
-keep class com.obinyxlabs.usbdisplay.Protocol$* { *; }
-keep class com.obinyxlabs.usbdisplay.StreamConfig { *; }
-keep class com.obinyxlabs.usbdisplay.StreamConfig$* { *; }
-keep class com.obinyxlabs.usbdisplay.AudioChunk { *; }
-keep class com.obinyxlabs.usbdisplay.AudioChunk$* { *; }
-keep class com.obinyxlabs.usbdisplay.CursorUpdate { *; }
-keep class com.obinyxlabs.usbdisplay.CursorUpdate$* { *; }
-keep class com.obinyxlabs.usbdisplay.RejectInfo { *; }
-keep class com.obinyxlabs.usbdisplay.RejectInfo$* { *; }
-keep class com.obinyxlabs.usbdisplay.Connection { *; }
-keep class com.obinyxlabs.usbdisplay.Connection$* { *; }
-keep class com.obinyxlabs.usbdisplay.MainActivity { *; }
-keep class com.obinyxlabs.usbdisplay.VideoDecoder { *; }
-keep class com.obinyxlabs.usbdisplay.AudioPlayer { *; }
-keep class com.obinyxlabs.usbdisplay.InputSender { *; }
-keep class com.obinyxlabs.usbdisplay.InputMode { *; }
-keep class com.obinyxlabs.usbdisplay.MouseCursorView { *; }

# Keep JNI native methods and MediaCodec/Surface/Audio framework hooks.
-keepclasseswithmembernames class * {
    native <methods>;
}
-keep class android.media.MediaCodec** { *; }
-keep class android.media.MediaFormat** { *; }
-keep class android.media.AudioTrack** { *; }

# Preserve warning and error logging in release builds for connection/auth/decoder diagnostics.
-keep class android.util.Log {
    public static int i(...);
    public static int w(...);
    public static int e(...);
}
