package io.github.m5devs.zaima

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.test.TestDispatcher
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.resetMain
import kotlinx.coroutines.test.runTest
import kotlinx.coroutines.test.setMain
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import java.io.File
import java.nio.file.Files

@OptIn(ExperimentalCoroutinesApi::class)
class ZaimaViewModelTest {

    private lateinit var dispatcher: TestDispatcher

    @Before
    fun setUp() {
        dispatcher = UnconfinedTestDispatcher()
        Dispatchers.setMain(dispatcher)
    }

    @After
    fun tearDown() {
        Dispatchers.resetMain()
    }

    @Test
    fun initialCapsComeFromTheEngine() = runTest {
        val viewModel = viewModel()
        assertEquals("test-os", viewModel.state.value.caps?.osName)
        assertEquals(8, viewModel.state.value.caps?.cpuCores)
    }

    @Test
    fun taskSelectionUpdatesTheDefaultFormat() = runTest {
        val viewModel = viewModel()
        viewModel.onTaskSelected(ZaimaTask.IMAGE)
        assertEquals(".webp", viewModel.state.value.format)
        viewModel.onTaskSelected(ZaimaTask.AUDIO)
        assertEquals(".mp3", viewModel.state.value.format)
    }

    @Test
    fun targetSizeErrorsBlockStarting() = runTest {
        val viewModel = viewModel()
        viewModel.onInputsSelected(listOf("content://docs/clip.mp4"))
        viewModel.onTargetSizeChanged("not-a-size")
        assertNotNull(viewModel.state.value.targetSizeError)

        viewModel.start()

        assertFalse(viewModel.state.value.isRunning)
        assertNotNull(viewModel.state.value.message)
    }

    @Test
    fun startRequiresInputs() = runTest {
        val viewModel = viewModel()
        viewModel.start()
        assertEquals("Choose at least one input file.", viewModel.state.value.message)
    }

    @Test
    fun cancellingWhileWaitingForOutputStopsTheQueue() = runTest {
        val viewModel = viewModel()
        viewModel.onInputsSelected(listOf("content://docs/clip.mp4"))
        viewModel.start()
        assertTrue(viewModel.state.value.awaitingOutput)

        viewModel.cancel()

        assertFalse(viewModel.state.value.isRunning)
        assertEquals("Cancelled", viewModel.state.value.stage)
    }

    @Test
    fun rejectingTheOutputPickerCancels() = runTest {
        val viewModel = viewModel()
        viewModel.onInputsSelected(listOf("content://docs/clip.mp4"))
        viewModel.start()

        viewModel.onOutputSelected(null)

        assertFalse(viewModel.state.value.isRunning)
        assertEquals("Cancelled", viewModel.state.value.stage)
    }

    @Test
    fun successfulConversionCopiesTheOutputAndFinishes() = runTest {
        val engine = FakeEngine()
        val bridge = FakeBridge()
        val viewModel = ZaimaViewModel(engine, bridge, dispatcher)
        viewModel.onInputsSelected(listOf("content://docs/clip.mp4"))
        viewModel.onTaskSelected(ZaimaTask.VIDEO)
        viewModel.start()

        assertEquals("clip.mp4", viewModel.state.value.pendingOutputName)
        viewModel.onOutputSelected("content://docs/result.mp4")

        assertEquals(1, engine.requests.size)
        assertEquals("content://docs/result.mp4", bridge.copiedOutputUri)
        assertFalse(viewModel.state.value.isRunning)
        assertEquals("Done", viewModel.state.value.stage)
        assertTrue(viewModel.state.value.lastResult.orEmpty().contains("Converted 1"))
    }

    @Test
    fun batchConversionRequestsAnOutputForEachInput() = runTest {
        val engine = FakeEngine()
        val bridge = FakeBridge()
        val viewModel = ZaimaViewModel(engine, bridge, dispatcher)
        viewModel.onInputsSelected(
            listOf("content://docs/one.mp4", "content://docs/two.mp4"),
        )
        viewModel.onTaskSelected(ZaimaTask.VIDEO)
        viewModel.start()

        viewModel.onOutputSelected("content://docs/one-out.mp4")
        assertEquals(1, engine.requests.size)
        assertTrue(viewModel.state.value.awaitingOutput)
        assertEquals("two.mp4", viewModel.state.value.pendingOutputName)

        viewModel.onOutputSelected("content://docs/two-out.mp4")
        assertEquals(2, engine.requests.size)
        assertFalse(viewModel.state.value.isRunning)
        assertEquals("Done", viewModel.state.value.stage)
    }

    @Test
    fun unsupportedBackendIsReported() = runTest {
        val engine = FakeEngine(status = 2)
        val viewModel = ZaimaViewModel(engine, FakeBridge(), dispatcher)
        viewModel.onInputsSelected(listOf("content://docs/clip.mp4"))
        viewModel.onTaskSelected(ZaimaTask.VIDEO)
        viewModel.start()
        viewModel.onOutputSelected("content://docs/result.mp4")

        assertEquals("Failed", viewModel.state.value.stage)
        assertTrue(viewModel.state.value.lastResult.orEmpty().contains("no media backend"))
    }

    @Test
    fun controlsUpdateState() = runTest {
        val viewModel = viewModel()
        viewModel.onPresetSelected(CompressionPreset.ARCHIVE)
        viewModel.onQualityChanged(150)
        viewModel.onStreamCopyChanged(true)
        viewModel.onEcoModeChanged(true)

        assertEquals(CompressionPreset.ARCHIVE, viewModel.state.value.preset)
        assertEquals(100, viewModel.state.value.quality)
        assertTrue(viewModel.state.value.streamCopy)
        assertTrue(viewModel.state.value.ecoMode)
    }

    private fun viewModel(): ZaimaViewModel =
        ZaimaViewModel(FakeEngine(), FakeBridge(), dispatcher)

    private class FakeEngine(private val status: Int = 0) : ZaimaEngine {
        val requests = mutableListOf<NativeJobRequest>()

        override fun systemCaps(): SystemCaps = SystemCaps(
            version = "0.1.0",
            osName = "test-os",
            archName = "arm64",
            cpuCores = 8,
            ecoThreads = 6,
            hasVulkan = false,
            hasHwVideoEnc = false,
            hwBackend = "none",
        )

        override fun runJob(
            request: NativeJobRequest,
            onProgress: (Float, String) -> Unit,
            onHandle: (Long) -> Unit,
        ): Int {
            requests += request
            onHandle(42L)
            onProgress(0.5f, "encoding")
            return status
        }

        override fun cancelJob(handle: Long) = Unit
    }

    private class FakeBridge : ZaimaFileBridge {
        var copiedOutputUri: String? = null
        var deletedUri: String? = null

        override fun displayName(uri: String): String = uri.substringAfterLast('/')

        override fun createWorkDirectory(): File = Files.createTempDirectory("zaima-test").toFile()

        override suspend fun copyToFile(uri: String, destination: File) {
            destination.writeText("input")
        }

        override suspend fun copyFromFile(source: File, uri: String) {
            copiedOutputUri = uri
        }

        override suspend fun deleteDocument(uri: String) {
            deletedUri = uri
        }

        override fun deleteRecursively(file: File) {
            file.deleteRecursively()
        }
    }
}
