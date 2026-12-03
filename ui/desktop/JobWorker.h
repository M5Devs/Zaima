#pragma once

#include "DesktopTypes.h"

#include <QObject>
#include <atomic>
#include <mutex>

/**
 * Runs queued jobs on a dedicated QThread.
 *
 * zaima_job_run() blocks this thread for the duration of one file, so the
 * queued runQueue() slot is intentionally long-running. Cancellation comes
 * from the UI thread through requestCancel(), which calls the thread-safe
 * zaima_job_cancel() on the active handle.
 */
class JobWorker : public QObject {
  Q_OBJECT

public:
  explicit JobWorker(QObject* parent = nullptr);
  ~JobWorker() override;

  /** Safe from any thread. Cancels the current job and stops the queue. */
  void requestCancel();

public slots:
  void runQueue(const QList<DesktopJob>& jobs, const DesktopSettings& settings);

signals:
  void jobStarted(int index, const QString& output_path);
  void progressChanged(int index, int permille, const QString& stage);
  void jobFinished(int index, int status, qint64 output_bytes, qint64 input_bytes);
  void queueFinished();

private:
  struct ProgressContext {
    JobWorker* worker;
    int index;
  };

  static void progressThunk(float progress, const char* stage, void* user_data);
  void handleProgress(int index, float progress, const char* stage);

  std::mutex job_mutex_;
  ZaimaJob* current_job_ = nullptr;
  std::atomic<bool> cancel_requested_{false};
};
