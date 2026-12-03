/*
 * Zaima core C ABI.
 *
 * This header is the only supported boundary between libzaima and the native
 * front ends (desktop C++, Android JNI, Apple Swift/ObjC). It must stay plain C
 * compatible and free of any UI, STL or third-party types.
 */

#ifndef ZAIMA_ZAIMA_H
#define ZAIMA_ZAIMA_H

#include <stdbool.h>
#include <stdint.h>

#if defined(_WIN32)
#  if defined(ZAIMA_STATIC)
#    define ZAIMA_API
#  elif defined(ZAIMA_BUILDING_LIBRARY)
#    define ZAIMA_API __declspec(dllexport)
#  else
#    define ZAIMA_API __declspec(dllimport)
#  endif
#elif defined(__GNUC__) || defined(__clang__)
#  define ZAIMA_API __attribute__((visibility("default")))
#else
#  define ZAIMA_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define ZAIMA_OS_NAME_MAX 32
#define ZAIMA_ARCH_NAME_MAX 32
#define ZAIMA_HW_BACKEND_MAX 32

/** Result code returned by every fallible core entry point. */
typedef enum ZaimaStatus {
  ZAIMA_OK = 0,
  ZAIMA_ERR_INVALID_ARG = 1,
  ZAIMA_ERR_UNSUPPORTED = 2,
  ZAIMA_ERR_OUT_OF_MEMORY = 3,
  ZAIMA_ERR_IO = 4,
  ZAIMA_ERR_BACKEND = 5,
  ZAIMA_ERR_INTERNAL = 6,
  ZAIMA_ERR_CANCELLED = 7,
  ZAIMA_ERR_ENGINE = 8
} ZaimaStatus;

/**
 * Static capabilities of the host machine.
 *
 * All strings are NUL terminated. `recommended_threads` already accounts for
 * leaving one or two logical cores free so the UI and OS stay responsive in
 * Eco (CPU-only) mode, and is never below 1.
 */
typedef struct ZaimaSystemCaps {
  uint32_t cpu_logical_cores;
  uint32_t recommended_threads;
  bool has_vulkan;
  bool has_hw_video_enc;
  char os_name[ZAIMA_OS_NAME_MAX];
  char arch_name[ZAIMA_ARCH_NAME_MAX];
  char hw_backend[ZAIMA_HW_BACKEND_MAX]; /**< "nvenc", "vaapi", ... or "none". */
} ZaimaSystemCaps;

/**
 * Kind of work a job performs.
 *
 * The numbering leaves room for new pipelines without breaking the ABI.
 */
typedef enum ZaimaTaskType {
  ZAIMA_TASK_IMAGE_PROCESS = 1,
  ZAIMA_TASK_VIDEO_PROCESS = 2,
  ZAIMA_TASK_AUDIO_PROCESS = 3,
  ZAIMA_TASK_AUDIO_TO_VIDEO = 4
} ZaimaTaskType;

/**
 * Tuning preset for video compression.
 *
 * Presets override `quality` with a rate factor tuned after HandBrake's
 * general-purpose presets. ZAIMA_PRESET_NONE keeps the manual quality mapping.
 */
typedef enum ZaimaCompressionPreset {
  ZAIMA_PRESET_NONE = 0,         /**< Manual quality / engine defaults. */
  ZAIMA_PRESET_ARCHIVE = 1,      /**< High quality (RF ~19), AAC stereo 160k. */
  ZAIMA_PRESET_WEB_BALANCED = 2, /**< Fast 1080p style (RF ~22), AAC stereo 128k. */
  ZAIMA_PRESET_TINY_MOBILE = 3   /**< RF ~27, caps to 720p, AAC stereo 96k. */
} ZaimaCompressionPreset;

/** Execution policy for a job. */
typedef enum ZaimaExecMode {
  ZAIMA_EXEC_AUTO = 0,    /**< Let the engine use its own defaults. */
  ZAIMA_EXEC_ECO_CPU = 1, /**< Cap concurrency and lower worker priority. */
  ZAIMA_EXEC_MAX_PERF = 2 /**< Use every logical core at normal priority. */
} ZaimaExecMode;

/** Hardware acceleration policy for video and audio jobs. */
typedef enum ZaimaAccelMode {
  ZAIMA_ACCEL_AUTO = 0,     /**< Try hardware first, fall back to CPU. */
  ZAIMA_ACCEL_CPU_ONLY = 1, /**< Never use a hardware encoder. */
  ZAIMA_ACCEL_GPU_ONLY = 2  /**< Fail if no hardware encoder can be used. */
} ZaimaAccelMode;

/**
 * Progress reporter invoked from the job's worker thread.
 *
 * @param progress Fractional progress in [0.0f, 1.0f].
 * @param stage    Static stage label such as "loading" or "encoding".
 * @param user_data Opaque pointer passed to zaima_job_run().
 *
 * The callback may call zaima_job_cancel() on the running job. It must not
 * call zaima_job_run() or zaima_job_destroy().
 */
typedef void (*ZaimaProgressCallback)(float progress, const char* stage, void* user_data);

/** Immutable description of a job, consumed by zaima_job_create(). */
typedef struct ZaimaJobOptions {
  ZaimaTaskType task_type;
  ZaimaExecMode exec_mode;
  const char* input_path;        /**< NUL terminated source path. */
  const char* output_path;       /**< NUL terminated destination path. */
  uint32_t target_width;         /**< 0 keeps the source width or scales by height. */
  uint32_t target_height;        /**< 0 keeps the source height or scales by width. */
  int32_t quality;               /**< 1-100, or -1 to let the engine choose. */
  bool overwrite;                /**< Replace an existing output file. */
  ZaimaAccelMode accel_mode;     /**< Hardware policy for video/audio jobs. */
  bool stream_copy;              /**< Remux without re-encoding when compatible. */
  const char* video_codec;       /**< NULL = auto from the output extension. */
  const char* audio_codec;       /**< NULL = auto from the output extension. */
  ZaimaCompressionPreset preset; /**< Video tuning preset; NONE keeps manual quality. */
  uint64_t target_size_bytes;    /**< 0 = disabled; otherwise the output size cap. */
  const char* cover_image_path;  /**< Cover for ZAIMA_TASK_AUDIO_TO_VIDEO, else NULL. */
} ZaimaJobOptions;

/** Opaque job handle. */
typedef struct ZaimaJob ZaimaJob;

/** Returns the libzaima version as a static "major.minor.patch" string. */
ZAIMA_API const char* zaima_get_version(void);

/** Returns a short static description of a status code. */
ZAIMA_API const char* zaima_status_string(ZaimaStatus status);

/**
 * Fills `out_caps` with the host capabilities.
 *
 * `out_caps` is fully overwritten. Passing NULL returns ZAIMA_ERR_INVALID_ARG.
 * The call performs no blocking I/O and is safe to repeat.
 */
ZAIMA_API ZaimaStatus zaima_get_system_caps(ZaimaSystemCaps* out_caps);

/**
 * Creates a job from `options` and copies every string it needs.
 *
 * Returns NULL when `options` is NULL, a required path is NULL or empty, the
 * task type, exec mode, accel mode or preset is unknown, `quality` is neither
 * -1 nor in [1, 100], or an AUDIO_TO_VIDEO job has no cover image.
 * The returned handle is released with zaima_job_destroy().
 */
ZAIMA_API ZaimaJob* zaima_job_create(const ZaimaJobOptions* options);

/**
 * Runs `job` synchronously on an internal worker thread.
 *
 * `cb` may be NULL. Progress callbacks are invoked from the worker thread, so
 * they must not block for long. Returns ZAIMA_ERR_CANCELLED if cancellation was
 * requested before the run or observed at a pipeline stage. A job may only be
 * run once at a time, and must not be destroyed while running.
 */
ZAIMA_API ZaimaStatus zaima_job_run(ZaimaJob* job, ZaimaProgressCallback cb, void* user_data);

/**
 * Requests cancellation of `job`.
 *
 * Safe to call from any thread, including from inside a progress callback.
 * Cancellation is sticky: a cancelled job stays cancelled for its lifetime.
 * Passing NULL is a no-op.
 */
ZAIMA_API void zaima_job_cancel(ZaimaJob* job);

/** Destroys a job. Must not be called while the job is running. NULL is a no-op. */
ZAIMA_API void zaima_job_destroy(ZaimaJob* job);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* ZAIMA_ZAIMA_H */
