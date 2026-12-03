package io.github.m5devs.zaima

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class ZaimaOptionsTest {

    @Test
    fun emptyTargetSizeDisablesTheCap() {
        assertEquals(TargetSizeResult.Valid(0L), ZaimaOptions.parseTargetSize("  "))
    }

    @Test
    fun parsesBinarySizeSuffixes() {
        assertEquals(26_214_400L, valid("25M"))
        assertEquals(10_485_760L, valid("10m"))
        assertEquals(26_214_400L, valid("25MB"))
        assertEquals(512_000L, valid("500K"))
        assertEquals(1_572_864L, valid("1.5M"))
        assertEquals(2_147_483_648L, valid("2GB"))
    }

    @Test
    fun rejectsInvalidOrTinySizes() {
        assertTrue(ZaimaOptions.parseTargetSize("abc") is TargetSizeResult.Invalid)
        assertTrue(ZaimaOptions.parseTargetSize("0") is TargetSizeResult.Invalid)
        assertTrue(ZaimaOptions.parseTargetSize("1K") is TargetSizeResult.Invalid)
        assertTrue(ZaimaOptions.parseTargetSize("10X") is TargetSizeResult.Invalid)
    }

    @Test
    fun choosesDefaultFormatsForTasks() {
        assertEquals(".webp", ZaimaOptions.defaultFormatForTask(ZaimaTask.IMAGE))
        assertEquals(".mp4", ZaimaOptions.defaultFormatForTask(ZaimaTask.VIDEO))
        assertEquals(".mp3", ZaimaOptions.defaultFormatForTask(ZaimaTask.AUDIO))
        assertEquals(".mp4", ZaimaOptions.defaultFormatForTask(ZaimaTask.AUDIO_TO_VIDEO))
        assertEquals(null, ZaimaOptions.defaultFormatForTask(ZaimaTask.AUTO))
    }

    @Test
    fun validatesTaskAndFormatCombinations() {
        assertTrue(ZaimaOptions.isValidCombination(ZaimaTask.IMAGE, ".webp"))
        assertFalse(ZaimaOptions.isValidCombination(ZaimaTask.IMAGE, ".mp4"))
        assertTrue(ZaimaOptions.isValidCombination(ZaimaTask.VIDEO, ".mkv"))
        assertFalse(ZaimaOptions.isValidCombination(ZaimaTask.VIDEO, ".mp3"))
        assertTrue(ZaimaOptions.isValidCombination(ZaimaTask.AUDIO, ".flac"))
        assertFalse(ZaimaOptions.isValidCombination(ZaimaTask.AUDIO, ".mp4"))
        assertTrue(ZaimaOptions.isValidCombination(ZaimaTask.AUDIO_TO_VIDEO, ".webm"))
        assertFalse(ZaimaOptions.isValidCombination(ZaimaTask.AUDIO_TO_VIDEO, ".mp3"))
        assertTrue(ZaimaOptions.isValidCombination(ZaimaTask.AUTO, ".mp4"))
    }

    @Test
    fun infersTasksFromFileNames() {
        assertEquals(ZaimaTask.IMAGE, ZaimaOptions.inferTask("photo.JPG"))
        assertEquals(ZaimaTask.AUDIO, ZaimaOptions.inferTask("voice.opus"))
        assertEquals(ZaimaTask.VIDEO, ZaimaOptions.inferTask("clip.webm"))
        assertEquals(ZaimaTask.VIDEO, ZaimaOptions.inferTask("no-extension"))
    }

    @Test
    fun buildsSafeOutputNames() {
        assertEquals("holiday.mp4", ZaimaOptions.outputName("holiday.mkv", ".mp4"))
        assertEquals("clip.mp4", ZaimaOptions.outputName("../clip.mov", ".mp4"))
        assertEquals("output.webp", ZaimaOptions.outputName("", ".webp"))
        assertEquals(".mov", ZaimaOptions.extensionOf("clip.mov"))
        assertEquals("", ZaimaOptions.extensionOf("clip"))
    }

    private fun valid(text: String): Long =
        (ZaimaOptions.parseTargetSize(text) as TargetSizeResult.Valid).bytes
}
