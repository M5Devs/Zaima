package io.github.m5devs.zaima

import android.content.Context
import android.net.Uri
import android.provider.DocumentsContract
import android.provider.OpenableColumns
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.io.File
import java.io.IOException
import java.util.UUID

/** Keeps Android ContentResolver details out of the ViewModel and JVM tests. */
interface ZaimaFileBridge {
    fun displayName(uri: String): String
    fun createWorkDirectory(): File
    suspend fun copyToFile(uri: String, destination: File)
    suspend fun copyFromFile(source: File, uri: String)
    suspend fun deleteDocument(uri: String)
    fun deleteRecursively(file: File)
}

class AndroidFileBridge(private val context: Context) : ZaimaFileBridge {
    override fun displayName(uri: String): String {
        val parsed = Uri.parse(uri)
        runCatching {
            context.contentResolver.query(
                parsed,
                arrayOf(OpenableColumns.DISPLAY_NAME),
                null,
                null,
                null,
            )?.use { cursor ->
                if (cursor.moveToFirst()) {
                    val index = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME)
                    if (index >= 0) {
                        cursor.getString(index)?.let { return it }
                    }
                }
            }
        }
        return parsed.lastPathSegment ?: "input"
    }

    override fun createWorkDirectory(): File =
        File(context.cacheDir, "zaima-${UUID.randomUUID()}").apply { mkdirs() }

    override suspend fun copyToFile(uri: String, destination: File) {
        withContext(Dispatchers.IO) {
            destination.parentFile?.mkdirs()
            val input = context.contentResolver.openInputStream(Uri.parse(uri))
                ?: throw IOException("Cannot open input document")
            input.use { source ->
                destination.outputStream().use { target -> source.copyTo(target) }
            }
        }
    }

    override suspend fun copyFromFile(source: File, uri: String) {
        withContext(Dispatchers.IO) {
            val output = context.contentResolver.openOutputStream(Uri.parse(uri), "wt")
                ?: throw IOException("Cannot open output document")
            output.use { target ->
                source.inputStream().use { input -> input.copyTo(target) }
            }
        }
    }

    override suspend fun deleteDocument(uri: String) {
        withContext(Dispatchers.IO) {
            runCatching {
                DocumentsContract.deleteDocument(context.contentResolver, Uri.parse(uri))
            }
        }
    }

    override fun deleteRecursively(file: File) {
        file.deleteRecursively()
    }
}
