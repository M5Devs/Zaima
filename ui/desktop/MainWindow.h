#pragma once

#include "DesktopTypes.h"

#include <QColor>
#include <QList>
#include <QMainWindow>
#include <QStringList>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QSlider;
class QSpinBox;
class QTableWidget;
class QThread;
class QWidget;
class JobWorker;

class MainWindow : public QMainWindow {
  Q_OBJECT

public:
  explicit MainWindow(QWidget* parent = nullptr);
  ~MainWindow() override;

protected:
  void dragEnterEvent(QDragEnterEvent* event) override;
  void dropEvent(QDropEvent* event) override;
  void closeEvent(QCloseEvent* event) override;

signals:
  void startWorkerQueue(QList<DesktopJob> jobs, DesktopSettings settings);

private slots:
  void addFiles();
  void removeSelected();
  void clearQueue();
  void startQueue();
  void cancelQueue();
  void browseOutputDirectory();
  void browseCoverImage();
  void onTaskChanged(int index);
  void onPresetChanged(int index);
  void onOutputModeChanged();
  void onJobStarted(int index, const QString& output_path);
  void onProgress(int index, int permille, const QString& stage);
  void onJobFinished(int index, int status, qint64 output_bytes, qint64 input_bytes);
  void onQueueFinished();

private:
  void buildUi();
  void applyStyle();
  void loadSystemCaps();
  void addPaths(const QStringList& paths);
  void appendRow(const QString& path);
  void setRunning(bool running);
  bool buildSettings(DesktopSettings* settings);
  QString outputPathFor(const QString& input) const;
  ZaimaTaskType taskFor(const QString& input) const;
  void setStatus(int row, const QString& text, const QColor& color);
  void updateQueueCount();
  void setFormatForTask(ZaimaTaskType task);
  void showMessage(const QString& title, const QString& text);

  QTableWidget* queue_table_ = nullptr;
  QLabel* queue_count_label_ = nullptr;
  QLabel* caps_label_ = nullptr;
  QLabel* current_label_ = nullptr;
  QLabel* stage_label_ = nullptr;
  QProgressBar* progress_bar_ = nullptr;

  QComboBox* task_combo_ = nullptr;
  QComboBox* format_combo_ = nullptr;
  QLineEdit* cover_edit_ = nullptr;
  QPushButton* cover_button_ = nullptr;
  QCheckBox* same_dir_check_ = nullptr;
  QLineEdit* output_dir_edit_ = nullptr;
  QPushButton* output_dir_button_ = nullptr;
  QCheckBox* overwrite_check_ = nullptr;

  QComboBox* preset_combo_ = nullptr;
  QSlider* quality_slider_ = nullptr;
  QSpinBox* quality_spin_ = nullptr;
  QLineEdit* target_size_edit_ = nullptr;
  QSpinBox* width_spin_ = nullptr;
  QSpinBox* height_spin_ = nullptr;
  QCheckBox* stream_copy_check_ = nullptr;

  QComboBox* accel_combo_ = nullptr;
  QCheckBox* eco_check_ = nullptr;

  QPushButton* add_button_ = nullptr;
  QPushButton* remove_button_ = nullptr;
  QPushButton* clear_button_ = nullptr;
  QPushButton* start_button_ = nullptr;
  QPushButton* cancel_button_ = nullptr;

  QWidget* settings_panel_ = nullptr;
  QThread* worker_thread_ = nullptr;
  JobWorker* worker_ = nullptr;
  bool running_ = false;
  bool cancel_requested_ = false;
};
