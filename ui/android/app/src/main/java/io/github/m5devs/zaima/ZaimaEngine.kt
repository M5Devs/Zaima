package io.github.m5devs.zaima

data class NativeJobRequest(
    val taskType: Int,
    val inputPath: String,
    val outputPath: String,
    val coverPath: String?,
    val quality: Int,
    val preset: Int,
    val targetSizeBytes: Long,
    val streamCopy: Boolean,
    val ecoMode: Boolean,
)

interface ZaimaEngine {
    fun systemCaps(): SystemCaps
    fun runJob(
        request: NativeJobRequest,
        onProgress: (Float, String) -> Unit,
        onHandle: (Long) -> Unit,
    ): Int
    fun cancelJob(handle: Long)
}

class NativeZaimaEngine : ZaimaEngine {
    override fun systemCaps(): SystemCaps = ZaimaNative.nativeGetSystemCaps()

    override fun runJob(
        request: NativeJobRequest,
        onProgress: (Float, String) -> Unit,
        onHandle: (Long) -> Unit,
    ): Int = ZaimaNative.nativeRunJob(
        request.taskType,
        request.inputPath,
        request.outputPath,
        request.coverPath,
        request.quality,
        request.preset,
        request.targetSizeBytes,
        request.streamCopy,
        request.ecoMode,
        onProgress,
        onHandle,
    )

    override fun cancelJob(handle: Long) = ZaimaNative.nativeCancelJob(handle)
}
