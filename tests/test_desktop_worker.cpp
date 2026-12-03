#include "DesktopTypes.h"
#include "JobWorker.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QList>
#include <QMetaObject>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <cstdio>

int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  qRegisterMetaType<DesktopJob>("DesktopJob");
  qRegisterMetaType<QList<DesktopJob>>("QList<DesktopJob>");
  qRegisterMetaType<DesktopSettings>("DesktopSettings");

  QTemporaryDir temporary;
  if (!temporary.isValid()) {
    std::fprintf(stderr, "desktop worker test: temporary directory failed\n");
    return 1;
  }

  const QString input_path = temporary.filePath(QStringLiteral("sample.ppm"));
  const QString output_path = temporary.filePath(QStringLiteral("sample.png"));

  QFile input(input_path);
  if (!input.open(QIODevice::WriteOnly)) {
    std::fprintf(stderr, "desktop worker test: could not create input\n");
    return 1;
  }
  input.write("P6\n32 24\n255\n");
  QByteArray pixels(32 * 24 * 3, '\0');
  for (int y = 0; y < 24; ++y) {
    for (int x = 0; x < 32; ++x) {
      const int offset = (y * 32 + x) * 3;
      pixels[offset] = static_cast<char>(x * 8);
      pixels[offset + 1] = static_cast<char>(y * 10);
      pixels[offset + 2] = static_cast<char>(128);
    }
  }
  input.write(pixels);
  input.close();

  DesktopSettings settings;
  settings.quality = 80;
  const DesktopJob job{input_path, output_path, ZAIMA_TASK_IMAGE_PROCESS};

  QThread thread;
  JobWorker worker;
  worker.moveToThread(&thread);

  bool started = false;
  bool progress_seen = false;
  bool queue_finished = false;
  int finished_status = -1;
  qint64 output_bytes = 0;
  qint64 input_bytes = 0;

  QObject::connect(
      &worker, &JobWorker::jobStarted, &app, [&started](int, const QString&) { started = true; },
      Qt::QueuedConnection);
  QObject::connect(
      &worker, &JobWorker::progressChanged, &app,
      [&progress_seen](int, int permille, const QString&) {
        if (permille >= 0) {
          progress_seen = true;
        }
      },
      Qt::QueuedConnection);
  QObject::connect(
      &worker, &JobWorker::jobFinished, &app,
      [&finished_status, &output_bytes, &input_bytes](int, int status, qint64 out, qint64 in) {
        finished_status = status;
        output_bytes = out;
        input_bytes = in;
      },
      Qt::QueuedConnection);
  QObject::connect(
      &worker, &JobWorker::queueFinished, &app,
      [&queue_finished]() {
        queue_finished = true;
        QCoreApplication::quit();
      },
      Qt::QueuedConnection);

  QTimer::singleShot(30000, &app, &QCoreApplication::quit);

  thread.start();
  QMetaObject::invokeMethod(&worker, "runQueue", Qt::QueuedConnection,
                            Q_ARG(QList<DesktopJob>, QList<DesktopJob>{job}),
                            Q_ARG(DesktopSettings, settings));
  app.exec();

  thread.quit();
  thread.wait();

  const bool ok = queue_finished && started && progress_seen && finished_status == ZAIMA_OK &&
                  input_bytes > 0 && output_bytes > 0 && QFileInfo::exists(output_path) &&
                  QFileInfo(output_path).size() > 0;
  if (!ok) {
    std::fprintf(stderr,
                 "desktop worker test failed: finished=%d started=%d progress=%d status=%d "
                 "in=%lld out=%lld exists=%d\n",
                 queue_finished ? 1 : 0, started ? 1 : 0, progress_seen ? 1 : 0, finished_status,
                 static_cast<long long>(input_bytes), static_cast<long long>(output_bytes),
                 QFileInfo::exists(output_path) ? 1 : 0);
    return 1;
  }

  std::printf("desktop worker test passed\n");
  return 0;
}
