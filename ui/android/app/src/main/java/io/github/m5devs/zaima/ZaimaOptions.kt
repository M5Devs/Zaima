package io.github.m5devs.zaima

import kotlin.math.roundToLong

enum class ZaimaTask(val label: String, val nativeValue: Int) {
    AUTO("Auto", 0),
    IMAGE("Image", 1),
    VIDEO("Video", 2),
    AUDIO("Audio", 3),
    AUDIO_TO_VIDEO("Audio + Cover -> Video", 4),
}

enum class CompressionPreset(val label: String, val nativeValue: Int) {
    NONE("None", 0),
    ARCHIVE("Archive", 1),
    WEB_BALANCED("Web Balanced", 2),
    TINY_MOBILE("Tiny Mobile", 3),
}

sealed interface TargetSizeResult {
    data class Valid(val bytes: Long) : TargetSizeResult
    data class Invalid(val message: String) : TargetSizeResult
}

object ZaimaOptions {
    val formats: List<String> = listOf(
        ".mp4", ".mkv", ".webm",
        ".mp3", ".aac", ".opus", ".flac", ".wav",
        ".webp", ".jpg", ".png", ".avif",
    )

    private val imageFormats = setOf(".webp", ".jpg", ".png", ".avif")
    private val videoFormats = setOf(".mp4", ".mkv", ".webm")
    private val audioFormats = setOf(".mp3", ".aac", ".opus", ".flac", ".wav")
    private val imageExtensions = setOf("png", "jpg", "jpeg", "webp", "avif", "bmp", "tif", "tiff", "gif")
    private val audioExtensions = setOf("mp3", "aac", "opus", "flac", "wav", "ogg", "m4a")
    private val sizePattern = Regex("""^(\d+(?:\.\d+)?)\s*([kKmMgG]?)\s*[bB]?$""")

    fun parseTargetSize(text: String): TargetSizeResult {
        val trimmed = text.trim()
        if (trimmed.isEmpty()) {
            return TargetSizeResult.Valid(0L)
        }
        val match = sizePattern.matchEntire(trimmed)
            ?: return TargetSizeResult.Invalid("Use a size such as 500K, 25M, 2GB or bytes.")
        val number = match.groupValues[1].toDoubleOrNull()
            ?: return TargetSizeResult.Invalid("The target size must be a number.")
        if (number <= 0.0) {
            return TargetSizeResult.Invalid("The target size must be greater than zero.")
        }
        val multiplier = when (match.groupValues[2].uppercase()) {
            "K" -> 1024.0
            "M" -> 1024.0 * 1024.0
            "G" -> 1024.0 * 1024.0 * 1024.0
            else -> 1.0
        }
        val bytes = (number * multiplier).roundToLong()
        if (bytes < 4096L) {
            return TargetSizeResult.Invalid("The target size must be at least 4 KB.")
        }
        if (bytes > 1_099_511_627_776L) {
            return TargetSizeResult.Invalid("The target size must be at most 1 TB.")
        }
        return TargetSizeResult.Valid(bytes)
    }

    fun inferTask(name: String): ZaimaTask {
        val extension = extensionOf(name).removePrefix(".").lowercase()
        return when {
            extension in imageExtensions -> ZaimaTask.IMAGE
            extension in audioExtensions -> ZaimaTask.AUDIO
            else -> ZaimaTask.VIDEO
        }
    }

    fun defaultFormatForTask(task: ZaimaTask): String? = when (task) {
        ZaimaTask.AUTO -> null
        ZaimaTask.IMAGE -> ".webp"
        ZaimaTask.VIDEO, ZaimaTask.AUDIO_TO_VIDEO -> ".mp4"
        ZaimaTask.AUDIO -> ".mp3"
    }

    fun isValidCombination(task: ZaimaTask, format: String): Boolean = when (task) {
        ZaimaTask.AUTO -> true
        ZaimaTask.IMAGE -> format in imageFormats
        ZaimaTask.VIDEO -> format in videoFormats
        ZaimaTask.AUDIO -> format in audioFormats
        ZaimaTask.AUDIO_TO_VIDEO -> format in videoFormats
    }

    fun outputName(inputName: String, format: String): String {
        val leaf = inputName.substringAfterLast('/').substringAfterLast('\\')
        val base = leaf.substringBeforeLast('.', leaf)
            .ifBlank { "output" }
            .replace(Regex("""[\\/:*?"<>|]"""), "_")
        return "$base$format"
    }

    fun extensionOf(name: String): String {
        val dot = name.lastIndexOf('.')
        return if (dot >= 0) name.substring(dot) else ""
    }
}
