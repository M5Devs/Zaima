package io.github.m5devs.zaima

import android.content.Intent
import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.ElevatedCard
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.ExposedDropdownMenuBox
import androidx.compose.material3.ExposedDropdownMenuDefaults
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.MenuAnchorType
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Scaffold
import androidx.compose.material3.SnackbarHost
import androidx.compose.material3.SnackbarHostState
import androidx.compose.material3.Slider
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TopAppBar
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import kotlin.math.roundToInt

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun ZaimaApp(viewModel: ZaimaViewModel) {
    val state by viewModel.state.collectAsStateWithLifecycle()
    val context = LocalContext.current
    val snackbarHostState = remember { SnackbarHostState() }

    val inputPicker = rememberLauncherForActivityResult(
        ActivityResultContracts.OpenMultipleDocuments(),
    ) { uris ->
        uris.forEach { uri ->
            runCatching {
                context.contentResolver.takePersistableUriPermission(
                    uri,
                    Intent.FLAG_GRANT_READ_URI_PERMISSION,
                )
            }
        }
        viewModel.onInputsSelected(uris.map(Uri::toString))
    }

    val coverPicker = rememberLauncherForActivityResult(
        ActivityResultContracts.OpenDocument(),
    ) { uri ->
        uri?.let {
            runCatching {
                context.contentResolver.takePersistableUriPermission(
                    it,
                    Intent.FLAG_GRANT_READ_URI_PERMISSION,
                )
            }
            viewModel.onCoverSelected(it.toString())
        }
    }

    val outputCreator = rememberLauncherForActivityResult(
        ActivityResultContracts.CreateDocument("*/*"),
    ) { uri ->
        viewModel.onOutputSelected(uri?.toString())
    }

    LaunchedEffect(state.pendingOutputName) {
        state.pendingOutputName?.let { outputCreator.launch(it) }
    }

    LaunchedEffect(state.message) {
        state.message?.let { message ->
            snackbarHostState.showSnackbar(message)
            viewModel.consumeMessage()
        }
    }

    Scaffold(
        topBar = {
            TopAppBar(
                title = { Text("Zaima", fontWeight = FontWeight.SemiBold) },
            )
        },
        snackbarHost = { SnackbarHost(snackbarHostState) },
    ) { innerPadding ->
        Column(
            modifier = Modifier
                .fillMaxSize()
                .padding(innerPadding)
                .verticalScroll(rememberScrollState())
                .padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(16.dp),
        ) {
            Text(
                text = "Convert and compress media on-device.",
                style = MaterialTheme.typography.headlineSmall,
                fontWeight = FontWeight.SemiBold,
            )
            Text(
                text = "Files are accessed only through Android's system document picker.",
                style = MaterialTheme.typography.bodyMedium,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )

            CapsCard(state)

            InputCard(
                state = state,
                onPickInputs = { inputPicker.launch(arrayOf("image/*", "video/*", "audio/*")) },
                onClearInputs = viewModel::clearInputs,
                onPickCover = { coverPicker.launch(arrayOf("image/*")) },
                onClearCover = viewModel::clearCover,
                onTaskSelected = viewModel::onTaskSelected,
                onFormatSelected = viewModel::onFormatSelected,
            )

            CompressionCard(
                state = state,
                onPresetSelected = viewModel::onPresetSelected,
                onQualityChanged = viewModel::onQualityChanged,
                onTargetSizeChanged = viewModel::onTargetSizeChanged,
                onStreamCopyChanged = viewModel::onStreamCopyChanged,
                onEcoModeChanged = viewModel::onEcoModeChanged,
            )

            ActionCard(
                state = state,
                canStart = canStart(state),
                onStart = viewModel::start,
                onCancel = viewModel::cancel,
            )

            Text(
                text = "No broad storage permission is requested. Selected documents remain under " +
                    "the user's control and temporary cache files are deleted after each job.",
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
        }
    }
}

private fun canStart(state: ZaimaUiState): Boolean =
    !state.isRunning &&
        state.inputs.isNotEmpty() &&
        state.targetSizeError == null &&
        (state.task != ZaimaTask.AUDIO_TO_VIDEO || state.cover != null) &&
        ZaimaOptions.isValidCombination(
            state.task,
            state.format,
        )

@Composable
private fun CapsCard(state: ZaimaUiState) {
    ElevatedCard(modifier = Modifier.fillMaxWidth()) {
        Column(
            modifier = Modifier.padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(6.dp),
        ) {
            Text("System", style = MaterialTheme.typography.titleMedium)
            val caps = state.caps
            if (caps != null) {
                Text("Zaima ${caps.version}", style = MaterialTheme.typography.titleLarge)
                Text(
                    "${caps.osName} / ${caps.archName}",
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
                Text("${caps.cpuCores} logical cores / Eco ${caps.ecoThreads} threads")
                val gpu = if (caps.hasHwVideoEnc) caps.hwBackend else "software fallback"
                Text("GPU: $gpu")
                if (caps.hasVulkan) {
                    Text("Vulkan detected")
                }
            } else {
                Text(
                    state.capsError ?: "Loading native capabilities...",
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
        }
    }
}

@Composable
private fun InputCard(
    state: ZaimaUiState,
    onPickInputs: () -> Unit,
    onClearInputs: () -> Unit,
    onPickCover: () -> Unit,
    onClearCover: () -> Unit,
    onTaskSelected: (ZaimaTask) -> Unit,
    onFormatSelected: (String) -> Unit,
) {
    ElevatedCard(modifier = Modifier.fillMaxWidth()) {
        Column(
            modifier = Modifier.padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            Text("Files and task", style = MaterialTheme.typography.titleMedium)

            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Button(onClick = onPickInputs, enabled = !state.isRunning) {
                    Text("Choose media files")
                }
                TextButton(
                    onClick = onClearInputs,
                    enabled = !state.isRunning && state.inputs.isNotEmpty(),
                ) {
                    Text("Clear")
                }
            }

            if (state.inputs.isEmpty()) {
                Text(
                    "No files selected. Pick one or more images, videos or audio files.",
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            } else {
                Text("${state.inputs.size} file(s) selected", fontWeight = FontWeight.Medium)
                state.inputs.take(8).forEach { input ->
                    Text(
                        text = input.name,
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                }
                if (state.inputs.size > 8) {
                    Text(
                        "+${state.inputs.size - 8} more",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                }
            }

            HorizontalDivider()

            SelectionDropdown(
                label = "Task",
                selected = state.task,
                options = ZaimaTask.entries,
                optionLabel = { it.label },
                onSelected = onTaskSelected,
                enabled = !state.isRunning,
            )

            SelectionDropdown(
                label = "Output format",
                selected = state.format,
                options = ZaimaOptions.formats,
                optionLabel = { it },
                onSelected = onFormatSelected,
                enabled = !state.isRunning,
            )

            if (state.task == ZaimaTask.AUDIO_TO_VIDEO) {
                HorizontalDivider()
                Text("Cover image", style = MaterialTheme.typography.titleSmall)
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    OutlinedButton(onClick = onPickCover, enabled = !state.isRunning) {
                        Text("Choose cover")
                    }
                    Text(
                        text = state.cover?.name ?: "Required for audio to video",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                        modifier = Modifier.weight(1f),
                    )
                    if (state.cover != null) {
                        TextButton(onClick = onClearCover, enabled = !state.isRunning) {
                            Text("Clear")
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun CompressionCard(
    state: ZaimaUiState,
    onPresetSelected: (CompressionPreset) -> Unit,
    onQualityChanged: (Int) -> Unit,
    onTargetSizeChanged: (String) -> Unit,
    onStreamCopyChanged: (Boolean) -> Unit,
    onEcoModeChanged: (Boolean) -> Unit,
) {
    ElevatedCard(modifier = Modifier.fillMaxWidth()) {
        Column(
            modifier = Modifier.padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            Text("Compression and performance", style = MaterialTheme.typography.titleMedium)

            SelectionDropdown(
                label = "Preset",
                selected = state.preset,
                options = CompressionPreset.entries,
                optionLabel = { it.label },
                onSelected = onPresetSelected,
                enabled = !state.isRunning,
            )

            Row(verticalAlignment = Alignment.CenterVertically) {
                Text("Quality", modifier = Modifier.weight(1f))
                Text("${state.quality}", fontWeight = FontWeight.Medium)
            }
            Slider(
                value = state.quality.toFloat(),
                onValueChange = { onQualityChanged(it.roundToInt()) },
                valueRange = 1f..100f,
                enabled = !state.isRunning && state.preset == CompressionPreset.NONE,
            )
            if (state.preset != CompressionPreset.NONE) {
                Text(
                    "The selected preset overrides manual quality.",
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }

            OutlinedTextField(
                value = state.targetSizeText,
                onValueChange = onTargetSizeChanged,
                modifier = Modifier.fillMaxWidth(),
                label = { Text("Target size") },
                placeholder = { Text("e.g. 25M - empty disables") },
                isError = state.targetSizeError != null,
                supportingText = {
                    state.targetSizeError?.let { Text(it) }
                },
                singleLine = true,
                enabled = !state.isRunning,
            )

            SettingSwitch(
                title = "Stream copy",
                subtitle = "Remux without re-encoding",
                checked = state.streamCopy,
                enabled = !state.isRunning,
                onCheckedChange = onStreamCopyChanged,
            )

            SettingSwitch(
                title = "Eco mode",
                subtitle = "Cap concurrency and lower worker priority",
                checked = state.ecoMode,
                enabled = !state.isRunning,
                onCheckedChange = onEcoModeChanged,
            )
        }
    }
}

@Composable
private fun ActionCard(
    state: ZaimaUiState,
    canStart: Boolean,
    onStart: () -> Unit,
    onCancel: () -> Unit,
) {
    ElevatedCard(modifier = Modifier.fillMaxWidth()) {
        Column(
            modifier = Modifier.padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(10.dp),
        ) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Text(
                    "Progress",
                    style = MaterialTheme.typography.titleMedium,
                    modifier = Modifier.weight(1f),
                )
                Text("${(state.progress * 100).roundToInt()}%")
            }
            LinearProgressIndicator(
                progress = { state.progress },
                modifier = Modifier
                    .fillMaxWidth()
                    .height(8.dp),
            )
            Text(
                text = if (state.awaitingOutput) "Waiting for output destination..." else state.stage,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            if (state.completed > 0) {
                Text("Completed ${state.completed} of ${state.inputs.size} file(s)")
            }
            state.lastResult?.let {
                Text(it, fontWeight = FontWeight.Medium)
            }

            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Button(
                    onClick = onStart,
                    enabled = canStart,
                    modifier = Modifier.weight(1f),
                ) {
                    Text(if (state.isRunning) "Running..." else "Start conversion")
                }
                if (state.isRunning) {
                    OutlinedButton(onClick = onCancel) {
                        Text("Cancel")
                    }
                }
            }
        }
    }
}

@Composable
private fun SettingSwitch(
    title: String,
    subtitle: String,
    checked: Boolean,
    enabled: Boolean,
    onCheckedChange: (Boolean) -> Unit,
) {
    Row(
        modifier = Modifier.fillMaxWidth(),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Column(modifier = Modifier.weight(1f)) {
            Text(title)
            Text(
                subtitle,
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
        }
        Spacer(modifier = Modifier.width(8.dp))
        Switch(checked = checked, onCheckedChange = onCheckedChange, enabled = enabled)
    }
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun <T> SelectionDropdown(
    label: String,
    selected: T,
    options: List<T>,
    optionLabel: (T) -> String,
    onSelected: (T) -> Unit,
    enabled: Boolean,
) {
    var expanded by remember { mutableStateOf(false) }
    ExposedDropdownMenuBox(
        expanded = expanded,
        onExpandedChange = { if (enabled) expanded = !expanded },
        modifier = Modifier.fillMaxWidth(),
    ) {
        OutlinedTextField(
            value = optionLabel(selected),
            onValueChange = {},
            readOnly = true,
            enabled = enabled,
            singleLine = true,
            label = { Text(label) },
            trailingIcon = { ExposedDropdownMenuDefaults.TrailingIcon(expanded) },
            modifier = Modifier
                .menuAnchor(MenuAnchorType.PrimaryNotEditable)
                .fillMaxWidth(),
        )
        ExposedDropdownMenu(
            expanded = expanded,
            onDismissRequest = { expanded = false },
        ) {
            options.forEach { option ->
                DropdownMenuItem(
                    text = { Text(optionLabel(option)) },
                    onClick = {
                        onSelected(option)
                        expanded = false
                    },
                )
            }
        }
    }
}
