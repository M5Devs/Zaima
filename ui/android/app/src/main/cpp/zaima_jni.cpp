#include "zaima/zaima.h"

#include <android/log.h>
#include <atomic>
#include <cstdint>
#include <jni.h>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

namespace {

constexpr const char* kLogTag = "ZaimaJNI";
constexpr const char* kSystemCapsClass = "io/github/m5devs/zaima/SystemCaps";

JavaVM* g_vm = nullptr;
jclass g_float_class = nullptr;
jmethodID g_float_constructor = nullptr;
jclass g_long_class = nullptr;
jmethodID g_long_constructor = nullptr;
jclass g_system_caps_class = nullptr;
jmethodID g_system_caps_constructor = nullptr;
jmethodID g_progress_invoke = nullptr;
jmethodID g_handle_invoke = nullptr;

std::mutex g_jobs_mutex;
std::unordered_map<jlong, ZaimaJob*> g_jobs;
std::atomic<jlong> g_next_handle{1};

struct ProgressContext {
  jobject callback;
};

void log_error(const char* message) {
  __android_log_print(ANDROID_LOG_ERROR, kLogTag, "%s", message);
}

class UtfChars {
public:
  UtfChars(JNIEnv* env, jstring value) : env_(env), value_(value) {
    if (value_ != nullptr) {
      chars_ = env_->GetStringUTFChars(value_, nullptr);
    }
  }

  ~UtfChars() {
    if (chars_ != nullptr) {
      env_->ReleaseStringUTFChars(value_, chars_);
    }
  }

  UtfChars(const UtfChars&) = delete;
  UtfChars& operator=(const UtfChars&) = delete;

  const char* get() const {
    return chars_;
  }

private:
  JNIEnv* env_;
  jstring value_;
  const char* chars_ = nullptr;
};

jint attach_current_thread(JNIEnv** env) {
#if defined(__ANDROID__)
  return g_vm->AttachCurrentThread(env, nullptr);
#else
  return g_vm->AttachCurrentThread(reinterpret_cast<void**>(env), nullptr);
#endif
}

bool take_pending_exception(JNIEnv* env) {
  if (!env->ExceptionCheck()) {
    return false;
  }
  env->ExceptionClear();
  return true;
}

jlong register_job(ZaimaJob* job) {
  const jlong handle = g_next_handle.fetch_add(1);
  const std::lock_guard<std::mutex> lock(g_jobs_mutex);
  g_jobs.emplace(handle, job);
  return handle;
}

void unregister_job(jlong handle) {
  const std::lock_guard<std::mutex> lock(g_jobs_mutex);
  g_jobs.erase(handle);
}

void cancel_job(jlong handle) {
  const std::lock_guard<std::mutex> lock(g_jobs_mutex);
  const auto iterator = g_jobs.find(handle);
  if (iterator != g_jobs.end()) {
    zaima_job_cancel(iterator->second);
  }
}

bool notify_handle(JNIEnv* env, jobject callback, jlong handle) {
  if (callback == nullptr || g_handle_invoke == nullptr || g_long_class == nullptr) {
    return false;
  }
  jobject boxed = env->NewObject(g_long_class, g_long_constructor, handle);
  if (boxed == nullptr) {
    take_pending_exception(env);
    return false;
  }
  jobject ignored = env->CallObjectMethod(callback, g_handle_invoke, boxed);
  env->DeleteLocalRef(boxed);
  if (ignored != nullptr) {
    env->DeleteLocalRef(ignored);
  }
  if (take_pending_exception(env)) {
    return false;
  }
  return true;
}

void progress_callback(float progress, const char* stage, void* user_data) {
  auto* context = static_cast<ProgressContext*>(user_data);
  if (context == nullptr || context->callback == nullptr || g_vm == nullptr) {
    return;
  }

  JNIEnv* env = nullptr;
  bool attached = false;
  const jint environment_status = g_vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
  if (environment_status == JNI_EDETACHED) {
    if (attach_current_thread(&env) != JNI_OK) {
      return;
    }
    attached = true;
  } else if (environment_status != JNI_OK) {
    return;
  }

  jobject boxed_progress =
      env->NewObject(g_float_class, g_float_constructor, static_cast<jfloat>(progress));
  jstring stage_text = env->NewStringUTF(stage != nullptr ? stage : "");
  if (boxed_progress != nullptr && stage_text != nullptr) {
    jobject ignored =
        env->CallObjectMethod(context->callback, g_progress_invoke, boxed_progress, stage_text);
    if (ignored != nullptr) {
      env->DeleteLocalRef(ignored);
    }
  }
  take_pending_exception(env);
  if (stage_text != nullptr) {
    env->DeleteLocalRef(stage_text);
  }
  if (boxed_progress != nullptr) {
    env->DeleteLocalRef(boxed_progress);
  }

  if (attached) {
    g_vm->DetachCurrentThread();
  }
}

}  // namespace

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
  g_vm = vm;
  JNIEnv* env = nullptr;
  if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
    return JNI_ERR;
  }

  jclass function2 = env->FindClass("kotlin/jvm/functions/Function2");
  jclass function1 = env->FindClass("kotlin/jvm/functions/Function1");
  jclass float_class = env->FindClass("java/lang/Float");
  jclass long_class = env->FindClass("java/lang/Long");
  jclass system_caps_class = env->FindClass(kSystemCapsClass);
  if (function2 == nullptr || function1 == nullptr || float_class == nullptr ||
      long_class == nullptr || system_caps_class == nullptr) {
    log_error("could not resolve JNI callback types");
    return JNI_ERR;
  }

  g_progress_invoke = env->GetMethodID(function2, "invoke",
                                       "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;");
  g_handle_invoke = env->GetMethodID(function1, "invoke", "(Ljava/lang/Object;)Ljava/lang/Object;");
  g_float_constructor = env->GetMethodID(float_class, "<init>", "(F)V");
  g_long_constructor = env->GetMethodID(long_class, "<init>", "(J)V");
  g_system_caps_constructor = env->GetMethodID(
      system_caps_class, "<init>",
      "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;IIZZLjava/lang/String;)V");

  g_float_class = static_cast<jclass>(env->NewGlobalRef(float_class));
  g_long_class = static_cast<jclass>(env->NewGlobalRef(long_class));
  g_system_caps_class = static_cast<jclass>(env->NewGlobalRef(system_caps_class));

  env->DeleteLocalRef(function2);
  env->DeleteLocalRef(function1);
  env->DeleteLocalRef(float_class);
  env->DeleteLocalRef(long_class);
  env->DeleteLocalRef(system_caps_class);

  if (g_progress_invoke == nullptr || g_handle_invoke == nullptr ||
      g_float_constructor == nullptr || g_long_constructor == nullptr ||
      g_system_caps_constructor == nullptr || g_float_class == nullptr || g_long_class == nullptr ||
      g_system_caps_class == nullptr) {
    log_error("could not resolve JNI method ids");
    return JNI_ERR;
  }

  return JNI_VERSION_1_6;
}

extern "C" JNIEXPORT void JNICALL JNI_OnUnload(JavaVM*, void*) {
  if (g_vm == nullptr) {
    return;
  }
  JNIEnv* env = nullptr;
  if (g_vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
    return;
  }
  if (g_float_class != nullptr) {
    env->DeleteGlobalRef(g_float_class);
    g_float_class = nullptr;
  }
  if (g_long_class != nullptr) {
    env->DeleteGlobalRef(g_long_class);
    g_long_class = nullptr;
  }
  if (g_system_caps_class != nullptr) {
    env->DeleteGlobalRef(g_system_caps_class);
    g_system_caps_class = nullptr;
  }
  g_vm = nullptr;
}

extern "C" JNIEXPORT jstring JNICALL
Java_io_github_m5devs_zaima_ZaimaNative_nativeGetVersion(JNIEnv* env, jobject) {
  return env->NewStringUTF(zaima_get_version());
}

extern "C" JNIEXPORT jobject JNICALL
Java_io_github_m5devs_zaima_ZaimaNative_nativeGetSystemCaps(JNIEnv* env, jobject) {
  ZaimaSystemCaps caps{};
  const ZaimaStatus status = zaima_get_system_caps(&caps);
  if (status != ZAIMA_OK) {
    return nullptr;
  }

  jstring version = env->NewStringUTF(zaima_get_version());
  jstring os_name = env->NewStringUTF(caps.os_name);
  jstring arch_name = env->NewStringUTF(caps.arch_name);
  jstring hw_backend = env->NewStringUTF(caps.hw_backend);
  if (version == nullptr || os_name == nullptr || arch_name == nullptr || hw_backend == nullptr) {
    if (version != nullptr) {
      env->DeleteLocalRef(version);
    }
    if (os_name != nullptr) {
      env->DeleteLocalRef(os_name);
    }
    if (arch_name != nullptr) {
      env->DeleteLocalRef(arch_name);
    }
    if (hw_backend != nullptr) {
      env->DeleteLocalRef(hw_backend);
    }
    return nullptr;
  }

  jobject result = env->NewObject(g_system_caps_class, g_system_caps_constructor, version, os_name,
                                  arch_name, static_cast<jint>(caps.cpu_logical_cores),
                                  static_cast<jint>(caps.recommended_threads),
                                  static_cast<jboolean>(caps.has_vulkan),
                                  static_cast<jboolean>(caps.has_hw_video_enc), hw_backend);
  env->DeleteLocalRef(version);
  env->DeleteLocalRef(os_name);
  env->DeleteLocalRef(arch_name);
  env->DeleteLocalRef(hw_backend);
  return result;
}

extern "C" JNIEXPORT jint JNICALL Java_io_github_m5devs_zaima_ZaimaNative_nativeRunJob(
    JNIEnv* env, jobject, jint task_type, jstring input_path, jstring output_path,
    jstring cover_path, jint quality, jint preset, jlong target_size_bytes, jboolean stream_copy,
    jboolean eco_mode, jobject on_progress, jobject on_handle) {
  if (input_path == nullptr || output_path == nullptr || on_progress == nullptr ||
      on_handle == nullptr) {
    return ZAIMA_ERR_INVALID_ARG;
  }

  const UtfChars input_chars(env, input_path);
  const UtfChars output_chars(env, output_path);
  const UtfChars cover_chars(env, cover_path);
  if (input_chars.get() == nullptr || output_chars.get() == nullptr ||
      (cover_path != nullptr && cover_chars.get() == nullptr)) {
    return ZAIMA_ERR_INVALID_ARG;
  }

  ZaimaJobOptions options{};
  options.task_type = static_cast<ZaimaTaskType>(task_type);
  options.exec_mode = eco_mode != JNI_FALSE ? ZAIMA_EXEC_ECO_CPU : ZAIMA_EXEC_AUTO;
  options.input_path = input_chars.get();
  options.output_path = output_chars.get();
  options.target_width = 0;
  options.target_height = 0;
  options.quality = quality;
  options.overwrite = true;
  options.accel_mode = ZAIMA_ACCEL_AUTO;
  options.stream_copy = stream_copy != JNI_FALSE;
  options.video_codec = nullptr;
  options.audio_codec = nullptr;
  options.preset = static_cast<ZaimaCompressionPreset>(preset);
  options.target_size_bytes = target_size_bytes > 0 ? static_cast<uint64_t>(target_size_bytes) : 0;
  options.cover_image_path = cover_path != nullptr ? cover_chars.get() : nullptr;

  ZaimaJob* job = zaima_job_create(&options);
  if (job == nullptr) {
    return ZAIMA_ERR_INVALID_ARG;
  }

  const jlong handle = register_job(job);
  if (!notify_handle(env, on_handle, handle)) {
    unregister_job(handle);
    zaima_job_destroy(job);
    return ZAIMA_ERR_INTERNAL;
  }

  jobject progress_global = env->NewGlobalRef(on_progress);
  if (progress_global == nullptr) {
    take_pending_exception(env);
    unregister_job(handle);
    zaima_job_destroy(job);
    return ZAIMA_ERR_OUT_OF_MEMORY;
  }

  ProgressContext context{progress_global};
  const ZaimaStatus status = zaima_job_run(job, &progress_callback, &context);

  env->DeleteGlobalRef(progress_global);
  unregister_job(handle);
  zaima_job_destroy(job);
  return static_cast<jint>(status);
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_m5devs_zaima_ZaimaNative_nativeCancelJob(JNIEnv*, jobject, jlong handle) {
  cancel_job(handle);
}

#if ZAIMA_JNI_TEST_HOOKS
extern "C" JNIEXPORT jint JNICALL
Java_io_github_m5devs_zaima_JniCallbackProbe_nativeRunCallbackProbe(JNIEnv* env, jobject,
                                                                    jint count,
                                                                    jobject on_progress) {
  if (on_progress == nullptr || count < 0) {
    return ZAIMA_ERR_INVALID_ARG;
  }
  jobject callback = env->NewGlobalRef(on_progress);
  if (callback == nullptr) {
    return ZAIMA_ERR_OUT_OF_MEMORY;
  }

  std::thread worker([callback, count]() {
    JNIEnv* worker_env = nullptr;
    bool attached = false;
    if (g_vm == nullptr ||
        g_vm->GetEnv(reinterpret_cast<void**>(&worker_env), JNI_VERSION_1_6) == JNI_EDETACHED) {
      if (g_vm == nullptr || attach_current_thread(&worker_env) != JNI_OK) {
        return;
      }
      attached = true;
    }

    for (jint index = 0; index < count; ++index) {
      jobject boxed =
          worker_env->NewObject(g_float_class, g_float_constructor,
                                static_cast<jfloat>(index + 1) / static_cast<jfloat>(count));
      jstring stage = worker_env->NewStringUTF("probe");
      if (boxed != nullptr && stage != nullptr) {
        jobject ignored = worker_env->CallObjectMethod(callback, g_progress_invoke, boxed, stage);
        if (ignored != nullptr) {
          worker_env->DeleteLocalRef(ignored);
        }
      }
      take_pending_exception(worker_env);
      if (stage != nullptr) {
        worker_env->DeleteLocalRef(stage);
      }
      if (boxed != nullptr) {
        worker_env->DeleteLocalRef(boxed);
      }
    }

    worker_env->DeleteGlobalRef(callback);
    if (attached) {
      g_vm->DetachCurrentThread();
    }
  });
  worker.join();
  return ZAIMA_OK;
}
#endif
