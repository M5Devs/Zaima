package io.github.m5devs.zaima

/** Mirrors ZaimaSystemCaps from the C ABI. */
data class SystemCaps(
    val version: String,
    val osName: String,
    val archName: String,
    val cpuCores: Int,
    val ecoThreads: Int,
    val hasVulkan: Boolean,
    val hasHwVideoEnc: Boolean,
    val hwBackend: String,
)
