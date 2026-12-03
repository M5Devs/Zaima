package io.github.m5devs.zaima

import androidx.test.ext.junit.runners.AndroidJUnit4
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotEquals
import org.junit.Test
import org.junit.runner.RunWith
import java.util.Collections

private object JniCallbackProbe {
    init {
        System.loadLibrary("zaima_jni")
    }

    external fun nativeRunCallbackProbe(
        count: Int,
        onProgress: (Float, String) -> Unit,
    ): Int
}

@RunWith(AndroidJUnit4::class)
class JniCallbackProbeTest {
    @Test
    fun callbacksArriveFromANativeWorkerThread() {
        val caller = Thread.currentThread()
        val values = Collections.synchronizedList(mutableListOf<Float>())
        val threads = Collections.synchronizedSet(mutableSetOf<String>())

        val status = JniCallbackProbe.nativeRunCallbackProbe(3) { progress, stage ->
            values += progress
            threads += Thread.currentThread().name
            assertEquals("probe", stage)
        }

        assertEquals(0, status)
        assertEquals(3, values.size)
        assertEquals(listOf(1f / 3f, 2f / 3f, 1f), values.toList())
        threads.forEach { assertNotEquals(caller.name, it) }
    }
}
