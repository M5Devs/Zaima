package io.github.m5devs.zaima

import android.app.Application
import androidx.lifecycle.ViewModel
import androidx.lifecycle.ViewModelProvider
import androidx.lifecycle.viewModelScope
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineDispatcher
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import java.io.File
import java.util.concurrent.atomic.AtomicLong

data class SelectedDocument(val uri: String, val name: String)

data class ZaimaUiState(
    val caps: SystemCaps? = null,
    val capsError: String? = null,
    val inputs: List<SelectedDocument> = emptyList(),
    val cover: SelectedDocument? = null,
    val task: ZaimaTask = ZaimaTask.AUTO,
    val format: String = ".mp4",
    val preset: CompressionPreset = CompressionPreset.NONE,
    val quality: Int = 80,
    val targetSizeText: String = "",
    val targetSizeError: String? = null,
    val streamCopy: Boolean = false,
    val ecoMode: Boolean = false,
    val isRunning: Boolean = false,
    val awaitingOutput: Boolean = false,
    val pendingOutputName: String? = null,
    val currentIndex: Int = 0,
    val completed: Int = 0,
    val progress: Float = 0f,
    val stage: String = "Idle",
    val message: String? = null,
    val lastResult: String? = null,
)

class ZaimaViewModel(
    private val engine: ZaimaEngine,
    private val fileBridge: ZaimaFileBridge,
    private val ioDispatcher: CoroutineDispatcher = Dispatchers.IO,
) : ViewModel() {

    private val _state = MutableStateFlow(ZaimaUiState())
    val state: StateFlow<ZaimaUiState> = _state.asStateFlow()

    private val activeHandle = AtomicLong(0L)

    @Volatile
    private var cancelRequested = false

    init {
        try {
            _state.update { it.copy(caps = engine.systemCaps()) }
        } catch (throwable: Throwable) {
            _state.update {
                it.copy(capsError = throwable.message ?: "Native library unavailable")
            }
        }
    }

    fun onInputsSelected(uris: List<String>) {
        if (state.value.isRunning) return
        val documents = uris.distinct().map {
            SelectedDocument(uri = it, name = fileBridge.displayName(it))
        }
        _state.update { current ->
            val inferredFormat = if (current.task == ZaimaTask.AUTO) {
                documents.firstOrNull()?.let { ZaimaOptions.defaultFormatForTask(inferTask(it.name)) }
            } else {
                null
            }
            current.copy(
                inputs = documents,
                format = inferredFormat ?: current.format,
                message = null,
                lastResult = null,
            )
        }
    }

    fun clearInputs() {
        if (state.value.isRunning) return
        _state.update { it.copy(inputs = emptyList(), message = null) }
    }

    fun onCoverSelected(uri: String) {
        if (state.value.isRunning) return
        _state.update {
            it.copy(cover = SelectedDocument(uri, fileBridge.displayName(uri)))
        }
    }

    fun clearCover() {
        if (state.value.isRunning) return
        _state.update { it.copy(cover = null) }
    }

    fun onTaskSelected(task: ZaimaTask) {
        if (state.value.isRunning) return
        _state.update { current ->
            current.copy(
                task = task,
                format = ZaimaOptions.defaultFormatForTask(task) ?: current.format,
                cover = if (task == ZaimaTask.AUDIO_TO_VIDEO) current.cover else null,
            )
        }
    }

    fun onFormatSelected(format: String) {
        if (state.value.isRunning) return
        _state.update { it.copy(format = format) }
    }

    fun onPresetSelected(preset: CompressionPreset) {
        if (state.value.isRunning) return
        _state.update { it.copy(preset = preset) }
    }

    fun onQualityChanged(quality: Int) {
        if (state.value.isRunning) return
        _state.update { it.copy(quality = quality.coerceIn(1, 100)) }
    }

    fun onTargetSizeChanged(text: String) {
        if (state.value.isRunning) return
        val error = (ZaimaOptions.parseTargetSize(text) as? TargetSizeResult.Invalid)?.message
        _state.update { it.copy(targetSizeText = text, targetSizeError = error) }
    }

    fun onStreamCopyChanged(enabled: Boolean) {
        if (state.value.isRunning) return
        _state.update { it.copy(streamCopy = enabled) }
    }

    fun onEcoModeChanged(enabled: Boolean) {
        if (state.value.isRunning) return
        _state.update { it.copy(ecoMode = enabled) }
    }

    fun start() {
        val current = state.value
        if (current.isRunning) return
        if (current.inputs.isEmpty()) {
            setMessage("Choose at least one input file.")
            return
        }
        if (current.task == ZaimaTask.AUDIO_TO_VIDEO && current.cover == null) {
            setMessage("Choose a cover image for Audio + Cover -> Video.")
            return
        }
        if (current.targetSizeError != null) {
            setMessage(current.targetSizeError)
            return
        }
        val invalidInput = current.inputs.firstOrNull {
            !ZaimaOptions.isValidCombination(resolveTask(current.task, it.name), current.format)
        }
        if (invalidInput != null) {
            setMessage("${current.format} is not a valid output for ${invalidInput.name}.")
            return
        }

        cancelRequested = false
        _state.update {
            it.copy(
                isRunning = true,
                awaitingOutput = true,
                pendingOutputName = ZaimaOptions.outputName(
                    it.inputs.first().name,
                    it.format,
                ),
                currentIndex = 0,
                completed = 0,
                progress = 0f,
                stage = "Preparing",
                message = null,
                lastResult = null,
            )
        }
    }

    fun onOutputSelected(uri: String?) {
        val current = state.value
        if (!current.isRunning || !current.awaitingOutput) return
        if (uri == null) {
            finish("Cancelled", "Output selection cancelled.")
            return
        }
        _state.update {
            it.copy(awaitingOutput = false, pendingOutputName = null, stage = "Preparing")
        }
        viewModelScope.launch(ioDispatcher) {
            runCurrent(uri)
        }
    }

    fun cancel() {
        val current = state.value
        if (!current.isRunning) return
        cancelRequested = true
        if (current.awaitingOutput) {
            finish("Cancelled", "Conversion cancelled.")
            return
        }
        val handle = activeHandle.getAndSet(0L)
        if (handle != 0L) {
            engine.cancelJob(handle)
        }
        _state.update { it.copy(stage = "Cancelling...") }
    }

    fun consumeMessage() {
        _state.update { it.copy(message = null) }
    }

    private suspend fun runCurrent(outputUri: String) {
        val current = state.value
        val index = current.currentIndex
        val input = current.inputs.getOrNull(index) ?: run {
            finish("Failed", "The input queue changed unexpectedly.")
            return
        }
        val task = resolveTask(current.task, input.name)
        val workDirectory = fileBridge.createWorkDirectory()
        var wroteOutput = false

        try {
            val inputFile = File(workDirectory, "input${ZaimaOptions.extensionOf(input.name)}")
            fileBridge.copyToFile(input.uri, inputFile)

            val coverFile = if (task == ZaimaTask.AUDIO_TO_VIDEO) {
                val cover = current.cover ?: error("Cover image is missing")
                File(workDirectory, "cover${ZaimaOptions.extensionOf(cover.name)}").also {
                    fileBridge.copyToFile(cover.uri, it)
                }
            } else {
                null
            }

            val outputFile = File(workDirectory, "output${current.format}")
            val targetSize = when (val parsed = ZaimaOptions.parseTargetSize(current.targetSizeText)) {
                is TargetSizeResult.Valid -> parsed.bytes
                is TargetSizeResult.Invalid -> error(parsed.message)
            }

            val request = NativeJobRequest(
                taskType = task.nativeValue,
                inputPath = inputFile.absolutePath,
                outputPath = outputFile.absolutePath,
                coverPath = coverFile?.absolutePath,
                quality = current.quality,
                preset = current.preset.nativeValue,
                targetSizeBytes = targetSize,
                streamCopy = current.streamCopy,
                ecoMode = current.ecoMode,
            )

            val status = engine.runJob(
                request = request,
                onProgress = { progress, stage ->
                    _state.update {
                        it.copy(
                            progress = progress.coerceIn(0f, 1f),
                            stage = stage.ifBlank { "Working" },
                        )
                    }
                },
                onHandle = { handle ->
                    activeHandle.set(handle)
                    if (cancelRequested) {
                        engine.cancelJob(handle)
                    }
                },
            )
            activeHandle.set(0L)

            if (status == STATUS_OK) {
                fileBridge.copyFromFile(outputFile, outputUri)
                wroteOutput = true
                if (cancelRequested) {
                    finish("Cancelled", "Conversion cancelled.")
                    return
                }
                val nextIndex = index + 1
                if (nextIndex < current.inputs.size) {
                    _state.update {
                        it.copy(
                            currentIndex = nextIndex,
                            completed = nextIndex,
                            progress = 0f,
                            stage = "Preparing",
                            awaitingOutput = true,
                            pendingOutputName = ZaimaOptions.outputName(
                                current.inputs[nextIndex].name,
                                current.format,
                            ),
                        )
                    }
                } else {
                    _state.update { it.copy(completed = nextIndex, progress = 1f) }
                    finish("Done", "Converted $nextIndex file(s).")
                }
            } else {
                if (!wroteOutput) {
                    fileBridge.deleteDocument(outputUri)
                }
                val stage = if (status == STATUS_CANCELLED) "Cancelled" else "Failed"
                val message = when (status) {
                    STATUS_CANCELLED -> "Conversion cancelled."
                    STATUS_UNSUPPORTED -> "This build has no media backend enabled."
                    else -> "Conversion failed (status $status)."
                }
                finish(stage, message)
            }
        } catch (cancellation: CancellationException) {
            throw cancellation
        } catch (throwable: Throwable) {
            if (!wroteOutput) {
                runCatching { fileBridge.deleteDocument(outputUri) }
            }
            finish("Failed", throwable.message ?: "Conversion failed.")
        } finally {
            activeHandle.set(0L)
            fileBridge.deleteRecursively(workDirectory)
        }
    }

    private fun finish(stage: String, message: String) {
        _state.update {
            it.copy(
                isRunning = false,
                awaitingOutput = false,
                pendingOutputName = null,
                stage = stage,
                message = message,
                lastResult = message,
            )
        }
    }

    private fun setMessage(message: String) {
        _state.update { it.copy(message = message) }
    }

    private fun inferTask(name: String): ZaimaTask = ZaimaOptions.inferTask(name)

    private fun resolveTask(selected: ZaimaTask, name: String): ZaimaTask =
        if (selected == ZaimaTask.AUTO) inferTask(name) else selected

    class Factory(private val application: Application) : ViewModelProvider.Factory {
        @Suppress("UNCHECKED_CAST")
        override fun <T : ViewModel> create(modelClass: Class<T>): T {
            if (!modelClass.isAssignableFrom(ZaimaViewModel::class.java)) {
                throw IllegalArgumentException("Unknown ViewModel class: ${modelClass.name}")
            }
            return ZaimaViewModel(
                engine = NativeZaimaEngine(),
                fileBridge = AndroidFileBridge(application),
                ioDispatcher = Dispatchers.IO,
            ) as T
        }
    }

    private companion object {
        const val STATUS_OK = 0
        const val STATUS_UNSUPPORTED = 2
        const val STATUS_CANCELLED = 7
    }
}
