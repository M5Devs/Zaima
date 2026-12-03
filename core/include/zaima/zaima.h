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

/** Result code returned by every fallible core entry point. */
typedef enum ZaimaStatus {
  ZAIMA_OK = 0,
  ZAIMA_ERR_INVALID_ARG = 1,
  ZAIMA_ERR_UNSUPPORTED = 2,
  ZAIMA_ERR_OUT_OF_MEMORY = 3,
  ZAIMA_ERR_IO = 4,
  ZAIMA_ERR_BACKEND = 5,
  ZAIMA_ERR_INTERNAL = 6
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
} ZaimaSystemCaps;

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

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* ZAIMA_ZAIMA_H */
