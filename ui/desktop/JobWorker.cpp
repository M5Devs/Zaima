#include "JobWorker.h"

#include <QByteArray>
#include <QFileInfo>
#include <QString>
#include <algorithm>

JobWorker::JobWorker(QObject* parent) : QObject(parent) {}

JobWorker::~JobWorker() {
  requestCancel();
}

void JobWorker::requestCancel() {
  cancel_requested_.store(true);
  std::lock_guard<std::mutex> lock(job_mutex_);
  if (current_job_ != nullptr) {
    zaima_job_cancel(current_job_);
  }
}

void JobWorker::runQueue(const QList<DesktopJob>& jobs, const DesktopSettings& settings) {
  cancel_requested_.store(false);

  for (int index = 0; index < jobs.size(); ++index) {
    if (cancel_requested_.load()) {
      break;
    }

    const DesktopJob& item = jobs.at(index);
    emit jobStarted(index, item.output_path);

    const QByteArray input_utf8 = item.input_path.toUtf8();
    const QByteArray output_utf8 = item.output_path.toUtf8();
    const QByteArray cover_utf8 = settings.cover_image_path.toUtf8();
    const qint64 input_bytes = QFileInfo(item.input_path).size();

    ZaimaJobOptions options{};
    options.task_type = item.task_type;
    options.exec_mode = settings.exec_mode;
    options.input_path = input_utf8.constData();
    options.output_path = output_utf8.constData();
    options.target_width = settings.target_width;
    options.target_height = settings.target_height;
    options.quality = settings.quality;
    options.overwrite = settings.overwrite;
    options.accel_mode = settings.accel_mode;
    options.stream_copy = settings.stream_copy;
    options.preset = settings.preset;
    options.target_size_bytes = settings.target_size_bytes;
    options.cover_image_path = item.task_type == ZAIMA_TASK_AUDIO_TO_VIDEO && !cover_utf8.isEmpty()
                                   ? cover_utf8.constData()
                                   : nullptr;

    ZaimaJob* job = zaima_job_create(&options);
    if (job == nullptr) {
      emit jobFinished(index, ZAIMA_ERR_INVALID_ARG, 0, input_bytes);
      continue;
    }

    {
      std::lock_guard<std::mutex> lock(job_mutex_);
      current_job_ = job;
    }
    if (cancel_requested_.load()) {
      zaima_job_cancel(job);
    }

    ProgressContext context{this, index};
    const ZaimaStatus status = zaima_job_run(job, &JobWorker::progressThunk, &context);

    {
      std::lock_guard<std::mutex> lock(job_mutex_);
      current_job_ = nullptr;
    }
    zaima_job_destroy(job);

    const qint64 output_bytes = QFileInfo(item.output_path).size();
    emit jobFinished(index, static_cast<int>(status), output_bytes, input_bytes);

    if (cancel_requested_.load()) {
      break;
    }
  }

  emit queueFinished();
}

void JobWorker::progressThunk(float progress, const char* stage, void* user_data) {
  auto* context = static_cast<ProgressContext*>(user_data);
  context->worker->handleProgress(context->index, progress, stage);
}

void JobWorker::handleProgress(int index, float progress, const char* stage) {
  const int permille = std::clamp(static_cast<int>(progress * 1000.0F + 0.5F), 0, 1000);
  emit progressChanged(index, permille, QString::fromUtf8(stage != nullptr ? stage : ""));
}
