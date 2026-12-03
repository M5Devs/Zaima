package io.github.m5devs.zaima

/** JNI entry points implemented in app/src/main/cpp/zaima_jni.cpp. */
object ZaimaNative {
    init {
        System.loadLibrary("zaima_jni")
    }

    external fun nativeGetVersion(): String

    external fun nativeGetSystemCaps(): SystemCaps

    external fun nativeRunJob(
        taskType: Int,
        inputPath: String,
        outputPath: String,
        coverPath: String?,
        quality: Int,
        preset: Int,
        targetSizeBytes: Long,
        streamCopy: Boolean,
        ecoMode: Boolean,
        onProgress: (Float, String) -> Unit,
        onHandle: (Long) -> Unit,
    ): Int

    external fun nativeCancelJob(handle: Long)
}
