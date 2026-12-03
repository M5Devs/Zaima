#pragma once

#include <QList>
#include <QMetaType>
#include <QString>
#include <zaima/zaima.h>

/** One row of the desktop batch queue. */
struct DesktopJob {
  QString input_path;
  QString output_path;
  ZaimaTaskType task_type = ZAIMA_TASK_VIDEO_PROCESS;
};

/** Snapshot of the controls, copied into the worker thread when a run starts. */
struct DesktopSettings {
  ZaimaCompressionPreset preset = ZAIMA_PRESET_NONE;
  ZaimaExecMode exec_mode = ZAIMA_EXEC_AUTO;
  ZaimaAccelMode accel_mode = ZAIMA_ACCEL_AUTO;
  int quality = 80;
  quint64 target_size_bytes = 0;
  quint32 target_width = 0;
  quint32 target_height = 0;
  bool overwrite = false;
  bool stream_copy = false;
  QString cover_image_path;
};

Q_DECLARE_METATYPE(DesktopJob)
Q_DECLARE_METATYPE(QList<DesktopJob>)
Q_DECLARE_METATYPE(DesktopSettings)
