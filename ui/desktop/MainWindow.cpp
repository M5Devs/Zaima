#include "MainWindow.h"

#include "JobWorker.h"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDir>
#include <QDirIterator>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMimeData>
#include <QModelIndex>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSlider>
#include <QSpinBox>
#include <QStatusBar>
#include <QStringList>
#include <QTableWidget>
#include <QThread>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>
#include <functional>
#include <optional>

namespace {

constexpr int kFileColumn = 0;
constexpr int kStatusColumn = 1;
constexpr int kSizeColumn = 2;
constexpr int kSavedColumn = 3;

const QStringList& imageExtensions() {
  static const QStringList extensions{"png", "jpg", "jpeg", "webp", "avif",
                                      "bmp", "tif", "tiff", "gif"};
  return extensions;
}

const QStringList& audioExtensions() {
  static const QStringList extensions{"mp3", "aac", "opus", "flac", "wav", "ogg", "m4a"};
  return extensions;
}

QString formatBytes(qint64 bytes) {
  if (bytes <= 0) {
    return QStringLiteral("—");
  }
  const double value = static_cast<double>(bytes);
  if (bytes < 1024) {
    return QStringLiteral("%1 B").arg(bytes);
  }
  if (bytes < 1024 * 1024) {
    return QStringLiteral("%1 KB").arg(value / 1024.0, 0, 'f', 1);
  }
  if (bytes < 1024LL * 1024 * 1024) {
    return QStringLiteral("%1 MB").arg(value / (1024.0 * 1024.0), 0, 'f', 1);
  }
  return QStringLiteral("%1 GB").arg(value / (1024.0 * 1024.0 * 1024.0), 0, 'f', 2);
}

std::optional<quint64> parseTargetSize(const QString& text, QString* error) {
  const QString trimmed = text.trimmed();
  if (trimmed.isEmpty()) {
    return quint64{0};
  }

  static const QRegularExpression expression(
      QStringLiteral("^(\\d+(?:\\.\\d+)?)\\s*([kKmMgG]?)\\s*[bB]?$"));
  const QRegularExpressionMatch match = expression.match(trimmed);
  if (!match.hasMatch()) {
    *error = QStringLiteral("Use a size such as 500K, 25M, 2GB or a raw byte count.");
    return std::nullopt;
  }

  bool ok = false;
  const double number = match.captured(1).toDouble(&ok);
  if (!ok || number <= 0.0) {
    *error = QStringLiteral("The target size must be greater than zero.");
    return std::nullopt;
  }

  quint64 multiplier = 1;
  const QString unit = match.captured(2).toUpper();
  if (unit == QStringLiteral("K")) {
    multiplier = 1024ULL;
  } else if (unit == QStringLiteral("M")) {
    multiplier = 1024ULL * 1024ULL;
  } else if (unit == QStringLiteral("G")) {
    multiplier = 1024ULL * 1024ULL * 1024ULL;
  }

  const double bytes = number * static_cast<double>(multiplier);
  if (bytes < 4096.0) {
    *error = QStringLiteral("The target size must be at least 4 KB.");
    return std::nullopt;
  }
  if (bytes > 1.0995e12) {
    *error = QStringLiteral("The target size must be at most 1 TB.");
    return std::nullopt;
  }
  return static_cast<quint64>(bytes);
}

QFrame* createCard(const QString& title, QVBoxLayout** body) {
  auto* card = new QFrame;
  card->setObjectName(QStringLiteral("Card"));
  auto* layout = new QVBoxLayout(card);
  layout->setContentsMargins(16, 14, 16, 16);
  layout->setSpacing(10);

  auto* title_label = new QLabel(title);
  title_label->setObjectName(QStringLiteral("SectionTitle"));
  layout->addWidget(title_label);
  *body = layout;
  return card;
}

void addField(QGridLayout* grid, int row, const QString& label, QWidget* widget) {
  auto* label_widget = new QLabel(label);
  label_widget->setObjectName(QStringLiteral("FieldLabel"));
  grid->addWidget(label_widget, row, 0);
  grid->addWidget(widget, row, 1);
}

}  // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
  setWindowTitle(QStringLiteral("Zaima — Media Converter"));
  setMinimumSize(1000, 760);
  resize(1180, 900);
  setAcceptDrops(true);

  buildUi();
  applyStyle();
  loadSystemCaps();

  worker_thread_ = new QThread(this);
  worker_ = new JobWorker;
  worker_->moveToThread(worker_thread_);

  connect(this, &MainWindow::startWorkerQueue, worker_, &JobWorker::runQueue, Qt::QueuedConnection);
  connect(worker_, &JobWorker::jobStarted, this, &MainWindow::onJobStarted, Qt::QueuedConnection);
  connect(worker_, &JobWorker::progressChanged, this, &MainWindow::onProgress,
          Qt::QueuedConnection);
  connect(worker_, &JobWorker::jobFinished, this, &MainWindow::onJobFinished, Qt::QueuedConnection);
  connect(worker_, &JobWorker::queueFinished, this, &MainWindow::onQueueFinished,
          Qt::QueuedConnection);
  connect(worker_thread_, &QThread::finished, worker_, &QObject::deleteLater);
  worker_thread_->start();

  statusBar()->setSizeGripEnabled(false);
  statusBar()->showMessage(
      QStringLiteral("Ready · Zaima %1").arg(QString::fromUtf8(zaima_get_version())));
  updateQueueCount();
}

MainWindow::~MainWindow() {
  if (worker_ != nullptr) {
    worker_->requestCancel();
  }
  if (worker_thread_ != nullptr) {
    worker_thread_->quit();
    worker_thread_->wait();
  }
}

void MainWindow::buildUi() {
  auto* root = new QWidget(this);
  root->setObjectName(QStringLiteral("Root"));
  setCentralWidget(root);

  auto* main_layout = new QVBoxLayout(root);
  main_layout->setContentsMargins(18, 18, 18, 14);
  main_layout->setSpacing(14);

  auto* header = new QFrame;
  header->setObjectName(QStringLiteral("HeaderCard"));
  auto* header_layout = new QHBoxLayout(header);
  header_layout->setContentsMargins(22, 18, 22, 18);

  auto* title_box = new QVBoxLayout;
  title_box->setSpacing(2);
  auto* title = new QLabel(QStringLiteral("Zaima"));
  title->setObjectName(QStringLiteral("Title"));
  auto* subtitle = new QLabel(QStringLiteral("Convert, compress and remux media in one queue"));
  subtitle->setObjectName(QStringLiteral("Subtitle"));
  title_box->addWidget(title);
  title_box->addWidget(subtitle);

  caps_label_ = new QLabel(QStringLiteral("Detecting system…"));
  caps_label_->setObjectName(QStringLiteral("CapsBadge"));
  caps_label_->setTextFormat(Qt::RichText);
  caps_label_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

  header_layout->addLayout(title_box);
  header_layout->addStretch();
  header_layout->addWidget(caps_label_);
  main_layout->addWidget(header);

  auto* content = new QHBoxLayout;
  content->setSpacing(14);

  auto* queue_card = new QFrame;
  queue_card->setObjectName(QStringLiteral("Card"));
  auto* queue_layout = new QVBoxLayout(queue_card);
  queue_layout->setContentsMargins(16, 14, 16, 16);
  queue_layout->setSpacing(10);

  auto* queue_header = new QHBoxLayout;
  auto* queue_title = new QLabel(QStringLiteral("Queue"));
  queue_title->setObjectName(QStringLiteral("SectionTitle"));
  queue_count_label_ = new QLabel(QStringLiteral("0 files"));
  queue_count_label_->setObjectName(QStringLiteral("Muted"));
  queue_header->addWidget(queue_title);
  queue_header->addStretch();
  queue_header->addWidget(queue_count_label_);
  queue_layout->addLayout(queue_header);

  queue_table_ = new QTableWidget(0, 4);
  queue_table_->setObjectName(QStringLiteral("QueueTable"));
  queue_table_->setHorizontalHeaderLabels({QStringLiteral("File"), QStringLiteral("Status"),
                                           QStringLiteral("Output size"), QStringLiteral("Saved")});
  queue_table_->setSelectionBehavior(QAbstractItemView::SelectRows);
  queue_table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
  queue_table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  queue_table_->setShowGrid(false);
  queue_table_->setAlternatingRowColors(true);
  queue_table_->setAcceptDrops(false);
  queue_table_->viewport()->setAcceptDrops(false);
  queue_table_->setDragDropMode(QAbstractItemView::NoDragDrop);
  queue_table_->verticalHeader()->setVisible(false);
  queue_table_->horizontalHeader()->setHighlightSections(false);
  queue_table_->horizontalHeader()->setSectionResizeMode(kFileColumn, QHeaderView::Stretch);
  queue_table_->horizontalHeader()->setSectionResizeMode(kStatusColumn,
                                                         QHeaderView::ResizeToContents);
  queue_table_->horizontalHeader()->setSectionResizeMode(kSizeColumn,
                                                         QHeaderView::ResizeToContents);
  queue_table_->horizontalHeader()->setSectionResizeMode(kSavedColumn,
                                                         QHeaderView::ResizeToContents);
  queue_table_->setCornerButtonEnabled(false);
  queue_table_->verticalHeader()->setDefaultSectionSize(30);
  queue_table_->horizontalHeaderItem(kFileColumn)
      ->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
  queue_table_->horizontalHeaderItem(kStatusColumn)
      ->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
  queue_table_->horizontalHeaderItem(kSizeColumn)
      ->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
  queue_table_->horizontalHeaderItem(kSavedColumn)
      ->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
  queue_layout->addWidget(queue_table_, 1);

  auto* queue_buttons = new QHBoxLayout;
  queue_buttons->setSpacing(8);
  add_button_ = new QPushButton(QStringLiteral("Add Files…"));
  remove_button_ = new QPushButton(QStringLiteral("Remove"));
  clear_button_ = new QPushButton(QStringLiteral("Clear"));
  queue_buttons->addWidget(add_button_);
  queue_buttons->addWidget(remove_button_);
  queue_buttons->addWidget(clear_button_);
  queue_buttons->addStretch();
  queue_layout->addLayout(queue_buttons);

  content->addWidget(queue_card, 1);

  auto* scroll = new QScrollArea;
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  scroll->setMinimumWidth(390);
  scroll->setMaximumWidth(470);

  settings_panel_ = new QWidget;
  settings_panel_->setObjectName(QStringLiteral("SettingsPanel"));
  auto* settings_layout = new QVBoxLayout(settings_panel_);
  settings_layout->setContentsMargins(0, 0, 0, 0);
  settings_layout->setSpacing(12);

  QVBoxLayout* task_body = nullptr;
  auto* task_card = createCard(QStringLiteral("Task & Output"), &task_body);
  auto* task_grid = new QGridLayout;
  task_grid->setHorizontalSpacing(10);
  task_grid->setVerticalSpacing(8);
  task_grid->setColumnStretch(1, 1);
  int row = 0;

  task_combo_ = new QComboBox;
  task_combo_->addItem(QStringLiteral("Auto (detect from input)"), 0);
  task_combo_->addItem(QStringLiteral("Image"), static_cast<int>(ZAIMA_TASK_IMAGE_PROCESS));
  task_combo_->addItem(QStringLiteral("Video"), static_cast<int>(ZAIMA_TASK_VIDEO_PROCESS));
  task_combo_->addItem(QStringLiteral("Audio"), static_cast<int>(ZAIMA_TASK_AUDIO_PROCESS));
  task_combo_->addItem(QStringLiteral("Audio + Cover → Video"),
                       static_cast<int>(ZAIMA_TASK_AUDIO_TO_VIDEO));
  addField(task_grid, row++, QStringLiteral("Task"), task_combo_);

  format_combo_ = new QComboBox;
  const QStringList formats{".mp4",  ".mkv", ".webm", ".mp3", ".aac", ".opus",
                            ".flac", ".wav", ".webp", ".jpg", ".png", ".avif"};
  for (const QString& extension : formats) {
    format_combo_->addItem(extension, extension);
  }
  addField(task_grid, row++, QStringLiteral("Output format"), format_combo_);

  cover_edit_ = new QLineEdit;
  cover_edit_->setPlaceholderText(QStringLiteral("Choose a cover image…"));
  cover_edit_->setEnabled(false);
  cover_button_ = new QPushButton(QStringLiteral("Browse…"));
  cover_button_->setEnabled(false);
  auto* cover_row = new QHBoxLayout;
  cover_row->setSpacing(6);
  cover_row->addWidget(cover_edit_, 1);
  cover_row->addWidget(cover_button_);
  auto* cover_label = new QLabel(QStringLiteral("Cover image"));
  cover_label->setObjectName(QStringLiteral("FieldLabel"));
  task_grid->addWidget(cover_label, row, 0);
  task_grid->addLayout(cover_row, row++, 1);

  same_dir_check_ = new QCheckBox(QStringLiteral("Same folder as input"));
  same_dir_check_->setChecked(true);
  task_grid->addWidget(same_dir_check_, row++, 0, 1, 2);

  output_dir_edit_ = new QLineEdit;
  output_dir_edit_->setPlaceholderText(QStringLiteral("Choose an output folder…"));
  output_dir_edit_->setEnabled(false);
  output_dir_button_ = new QPushButton(QStringLiteral("Browse…"));
  output_dir_button_->setEnabled(false);
  auto* output_row = new QHBoxLayout;
  output_row->setSpacing(6);
  output_row->addWidget(output_dir_edit_, 1);
  output_row->addWidget(output_dir_button_);
  auto* output_label = new QLabel(QStringLiteral("Output folder"));
  output_label->setObjectName(QStringLiteral("FieldLabel"));
  task_grid->addWidget(output_label, row, 0);
  task_grid->addLayout(output_row, row++, 1);

  overwrite_check_ = new QCheckBox(QStringLiteral("Overwrite existing files"));
  task_grid->addWidget(overwrite_check_, row++, 0, 1, 2);

  task_body->addLayout(task_grid);
  settings_layout->addWidget(task_card);

  QVBoxLayout* compression_body = nullptr;
  auto* compression_card = createCard(QStringLiteral("Compression"), &compression_body);
  auto* compression_grid = new QGridLayout;
  compression_grid->setHorizontalSpacing(10);
  compression_grid->setVerticalSpacing(8);
  compression_grid->setColumnStretch(1, 1);
  row = 0;

  preset_combo_ = new QComboBox;
  preset_combo_->addItem(QStringLiteral("None (manual quality)"),
                         static_cast<int>(ZAIMA_PRESET_NONE));
  preset_combo_->addItem(QStringLiteral("Archive"), static_cast<int>(ZAIMA_PRESET_ARCHIVE));
  preset_combo_->addItem(QStringLiteral("Web Balanced"),
                         static_cast<int>(ZAIMA_PRESET_WEB_BALANCED));
  preset_combo_->addItem(QStringLiteral("Tiny Mobile"), static_cast<int>(ZAIMA_PRESET_TINY_MOBILE));
  addField(compression_grid, row++, QStringLiteral("Preset"), preset_combo_);

  quality_slider_ = new QSlider(Qt::Horizontal);
  quality_slider_->setRange(1, 100);
  quality_slider_->setValue(80);
  quality_spin_ = new QSpinBox;
  quality_spin_->setRange(1, 100);
  quality_spin_->setValue(80);
  quality_spin_->setFixedWidth(70);
  auto* quality_row = new QHBoxLayout;
  quality_row->setSpacing(8);
  quality_row->addWidget(quality_slider_, 1);
  quality_row->addWidget(quality_spin_);
  auto* quality_label = new QLabel(QStringLiteral("Quality"));
  quality_label->setObjectName(QStringLiteral("FieldLabel"));
  compression_grid->addWidget(quality_label, row, 0);
  compression_grid->addLayout(quality_row, row++, 1);

  target_size_edit_ = new QLineEdit;
  target_size_edit_->setPlaceholderText(QStringLiteral("e.g. 25M — empty disables"));
  addField(compression_grid, row++, QStringLiteral("Target size"), target_size_edit_);

  auto* target_hint = new QLabel(QStringLiteral("Accepts K, M and G suffixes."));
  target_hint->setObjectName(QStringLiteral("Muted"));
  compression_grid->addWidget(target_hint, row++, 1);

  width_spin_ = new QSpinBox;
  width_spin_->setRange(0, 16384);
  width_spin_->setSpecialValueText(QStringLiteral("Auto"));
  width_spin_->setValue(0);
  height_spin_ = new QSpinBox;
  height_spin_->setRange(0, 16384);
  height_spin_->setSpecialValueText(QStringLiteral("Auto"));
  height_spin_->setValue(0);
  auto* resize_row = new QHBoxLayout;
  resize_row->setSpacing(6);
  resize_row->addWidget(width_spin_);
  auto* multiply = new QLabel(QStringLiteral("×"));
  multiply->setObjectName(QStringLiteral("Muted"));
  resize_row->addWidget(multiply);
  resize_row->addWidget(height_spin_);
  auto* resize_hint = new QLabel(QStringLiteral("0 = auto"));
  resize_hint->setObjectName(QStringLiteral("Muted"));
  resize_row->addWidget(resize_hint);
  resize_row->addStretch();
  auto* resize_label = new QLabel(QStringLiteral("Resize"));
  resize_label->setObjectName(QStringLiteral("FieldLabel"));
  compression_grid->addWidget(resize_label, row, 0);
  compression_grid->addLayout(resize_row, row++, 1);

  stream_copy_check_ = new QCheckBox(QStringLiteral("Stream copy (remux without re-encoding)"));
  compression_grid->addWidget(stream_copy_check_, row++, 0, 1, 2);

  compression_body->addLayout(compression_grid);
  settings_layout->addWidget(compression_card);

  QVBoxLayout* performance_body = nullptr;
  auto* performance_card = createCard(QStringLiteral("Hardware & Eco"), &performance_body);
  auto* performance_grid = new QGridLayout;
  performance_grid->setHorizontalSpacing(10);
  performance_grid->setVerticalSpacing(8);
  performance_grid->setColumnStretch(1, 1);
  row = 0;

  accel_combo_ = new QComboBox;
  accel_combo_->addItem(QStringLiteral("Auto (GPU → CPU fallback)"),
                        static_cast<int>(ZAIMA_ACCEL_AUTO));
  accel_combo_->addItem(QStringLiteral("CPU only"), static_cast<int>(ZAIMA_ACCEL_CPU_ONLY));
  accel_combo_->addItem(QStringLiteral("GPU only"), static_cast<int>(ZAIMA_ACCEL_GPU_ONLY));
  addField(performance_grid, row++, QStringLiteral("Acceleration"), accel_combo_);

  eco_check_ = new QCheckBox(QStringLiteral("Eco mode (keep weak CPUs responsive)"));
  performance_grid->addWidget(eco_check_, row++, 0, 1, 2);

  auto* performance_hint = new QLabel(
      QStringLiteral("Jobs run sequentially on a background thread; the window stays responsive."));
  performance_hint->setObjectName(QStringLiteral("Muted"));
  performance_hint->setWordWrap(true);
  performance_grid->addWidget(performance_hint, row++, 0, 1, 2);

  performance_body->addLayout(performance_grid);
  settings_layout->addWidget(performance_card);
  settings_layout->addStretch();

  scroll->setWidget(settings_panel_);
  content->addWidget(scroll, 0);
  main_layout->addLayout(content, 1);

  auto* progress_card = new QFrame;
  progress_card->setObjectName(QStringLiteral("Card"));
  auto* progress_layout = new QVBoxLayout(progress_card);
  progress_layout->setContentsMargins(16, 12, 16, 14);
  progress_layout->setSpacing(8);

  auto* progress_header = new QHBoxLayout;
  current_label_ = new QLabel(QStringLiteral("No active job"));
  current_label_->setObjectName(QStringLiteral("CurrentJob"));
  stage_label_ = new QLabel(QStringLiteral("Idle"));
  stage_label_->setObjectName(QStringLiteral("Muted"));
  stage_label_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  progress_header->addWidget(current_label_, 1);
  progress_header->addWidget(stage_label_);
  progress_layout->addLayout(progress_header);

  progress_bar_ = new QProgressBar;
  progress_bar_->setRange(0, 1000);
  progress_bar_->setValue(0);
  progress_bar_->setTextVisible(false);
  progress_bar_->setFixedHeight(12);
  progress_layout->addWidget(progress_bar_);

  auto* progress_actions = new QHBoxLayout;
  cancel_button_ = new QPushButton(QStringLiteral("Cancel"));
  cancel_button_->setObjectName(QStringLiteral("Danger"));
  cancel_button_->setEnabled(false);
  start_button_ = new QPushButton(QStringLiteral("Start Queue"));
  start_button_->setObjectName(QStringLiteral("Primary"));
  start_button_->setMinimumWidth(150);
  start_button_->setEnabled(false);
  progress_actions->addWidget(cancel_button_);
  progress_actions->addStretch();
  progress_actions->addWidget(start_button_);
  progress_layout->addLayout(progress_actions);
  main_layout->addWidget(progress_card);

  connect(add_button_, &QPushButton::clicked, this, &MainWindow::addFiles);
  connect(remove_button_, &QPushButton::clicked, this, &MainWindow::removeSelected);
  connect(clear_button_, &QPushButton::clicked, this, &MainWindow::clearQueue);
  connect(start_button_, &QPushButton::clicked, this, &MainWindow::startQueue);
  connect(cancel_button_, &QPushButton::clicked, this, &MainWindow::cancelQueue);
  connect(output_dir_button_, &QPushButton::clicked, this, &MainWindow::browseOutputDirectory);
  connect(cover_button_, &QPushButton::clicked, this, &MainWindow::browseCoverImage);
  connect(same_dir_check_, &QCheckBox::toggled, this, &MainWindow::onOutputModeChanged);
  connect(task_combo_, &QComboBox::currentIndexChanged, this, &MainWindow::onTaskChanged);
  connect(preset_combo_, &QComboBox::currentIndexChanged, this, &MainWindow::onPresetChanged);
  connect(quality_slider_, &QSlider::valueChanged, quality_spin_, &QSpinBox::setValue);
  connect(quality_spin_, &QSpinBox::valueChanged, quality_slider_, &QSlider::setValue);

  onPresetChanged(preset_combo_->currentIndex());
}

void MainWindow::applyStyle() {
  setStyleSheet(QStringLiteral(R"QSS(
    QWidget#Root { background: #f2f5fa; }
    QWidget#SettingsPanel { background: transparent; }
    QFrame#HeaderCard {
      background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #1e3a8a, stop:1 #2563eb);
      border-radius: 14px;
    }
    QLabel#Title { color: #ffffff; font-size: 27px; font-weight: 700; }
    QLabel#Subtitle { color: #dbeafe; font-size: 12px; }
    QLabel#CapsBadge {
      background: #2f4f9e;
      border: 1px solid #5b7bd5;
      border-radius: 9px;
      color: #f8fafc;
      font-size: 12px;
      padding: 7px 12px;
    }
    QFrame#Card { background: #ffffff; border: 1px solid #e4e8f0; border-radius: 12px; }
    QLabel#SectionTitle { color: #0f172a; font-size: 14px; font-weight: 700; }
    QLabel#FieldLabel { color: #475569; font-size: 12px; }
    QLabel#Muted { color: #6b7280; font-size: 11px; }
    QLabel#CurrentJob { color: #0f172a; font-weight: 600; }
    QPushButton {
      background: #ffffff;
      border: 1px solid #d5dbe7;
      border-radius: 8px;
      color: #1f2937;
      padding: 6px 13px;
    }
    QPushButton:hover { background: #f3f6fb; }
    QPushButton:pressed { background: #e8eef9; }
    QPushButton:disabled { background: #f7f8fa; border-color: #e5e7eb; color: #9ca3af; }
    QPushButton#Primary {
      background: #2563eb;
      border: none;
      color: #ffffff;
      font-weight: 600;
      padding: 8px 18px;
    }
    QPushButton#Primary:hover { background: #1d4ed8; }
    QPushButton#Primary:disabled { background: #bfdbfe; color: #eff6ff; }
    QPushButton#Danger {
      background: #fff1f2;
      border: 1px solid #fecdd3;
      color: #be123c;
    }
    QPushButton#Danger:hover { background: #ffe4e6; }
    QPushButton#Danger:disabled {
      background: #f8fafc;
      border-color: #e5e7eb;
      color: #cbd5e1;
    }
    QComboBox, QLineEdit, QSpinBox {
      background: #ffffff;
      border: 1px solid #d5dbe7;
      border-radius: 8px;
      min-height: 20px;
      padding: 5px 9px;
      selection-background-color: #2563eb;
    }
    QComboBox:disabled, QLineEdit:disabled, QSpinBox:disabled {
      background: #f8fafc;
      color: #9ca3af;
    }
    QComboBox QAbstractItemView {
      background: #ffffff;
      border: 1px solid #d5dbe7;
      selection-background-color: #e8efff;
      selection-color: #1e3a8a;
    }
    QCheckBox { color: #1f2937; spacing: 7px; }
    QSlider::groove:horizontal { background: #e2e8f0; border-radius: 2px; height: 5px; }
    QSlider::sub-page:horizontal { background: #2563eb; border-radius: 2px; }
    QSlider::handle:horizontal {
      background: #ffffff;
      border: 2px solid #2563eb;
      border-radius: 8px;
      margin: -6px 0;
      width: 14px;
    }
    QProgressBar { background: #e2e8f0; border: none; border-radius: 6px; }
    QProgressBar::chunk { background: #2563eb; border-radius: 6px; }
    QTableWidget {
      background: transparent;
      border: none;
      gridline-color: transparent;
      selection-background-color: #e8efff;
      selection-color: #0f172a;
    }
    QTableWidget::item { padding: 6px 8px; }
    QHeaderView::section {
      background: #f8fafc;
      border: none;
      border-bottom: 1px solid #e8edf5;
      color: #64748b;
      font-weight: 600;
      padding: 7px 8px;
    }
    QScrollArea { background: transparent; }
    QStatusBar { color: #64748b; }
  )QSS"));
}

void MainWindow::loadSystemCaps() {
  ZaimaSystemCaps caps{};
  if (zaima_get_system_caps(&caps) != ZAIMA_OK) {
    caps_label_->setText(QStringLiteral("System info unavailable"));
    return;
  }

  QString backend = QString::fromUtf8(caps.hw_backend).trimmed();
  if (backend.isEmpty() || backend.compare(QStringLiteral("none"), Qt::CaseInsensitive) == 0) {
    backend = QStringLiteral("none");
  }

  caps_label_->setText(
      QStringLiteral("<b>%1</b> · %2<br/>%3 logical cores · Eco %4 threads · GPU: %5")
          .arg(QString::fromUtf8(caps.os_name).toHtmlEscaped(),
               QString::fromUtf8(caps.arch_name).toHtmlEscaped())
          .arg(caps.cpu_logical_cores)
          .arg(caps.recommended_threads)
          .arg(backend.toHtmlEscaped()));
}

void MainWindow::addFiles() {
  if (running_) {
    return;
  }
  const QString filter = QStringLiteral(
      "Media files (*.png *.jpg *.jpeg *.webp *.avif *.bmp *.tif *.tiff *.gif *.mp4 *.mkv "
      "*.webm *.mov *.avi *.mp3 *.aac *.opus *.flac *.wav *.ogg *.m4a);;All files (*)");
  const QStringList files =
      QFileDialog::getOpenFileNames(this, QStringLiteral("Add files"), QDir::homePath(), filter);
  addPaths(files);
}

void MainWindow::addPaths(const QStringList& paths) {
  if (running_) {
    return;
  }

  QStringList files;
  for (const QString& path : paths) {
    const QFileInfo info(path);
    if (info.isDir()) {
      QDirIterator iterator(info.absoluteFilePath(), QDir::Files, QDirIterator::Subdirectories);
      while (iterator.hasNext()) {
        files.append(iterator.next());
      }
    } else if (info.isFile()) {
      files.append(info.absoluteFilePath());
    }
  }
  files.sort(Qt::CaseInsensitive);

  for (const QString& file : files) {
    bool duplicate = false;
    for (int row = 0; row < queue_table_->rowCount(); ++row) {
      const QTableWidgetItem* item = queue_table_->item(row, kFileColumn);
      if (item != nullptr && item->data(Qt::UserRole).toString() == file) {
        duplicate = true;
        break;
      }
    }
    if (!duplicate) {
      appendRow(file);
    }
  }
  updateQueueCount();
}

void MainWindow::appendRow(const QString& path) {
  const int row = queue_table_->rowCount();
  queue_table_->insertRow(row);

  auto* file_item = new QTableWidgetItem(QFileInfo(path).fileName());
  file_item->setData(Qt::UserRole, path);
  file_item->setToolTip(path);
  queue_table_->setItem(row, kFileColumn, file_item);

  auto* status_item = new QTableWidgetItem(QStringLiteral("Pending"));
  status_item->setForeground(QColor(QStringLiteral("#6b7280")));
  queue_table_->setItem(row, kStatusColumn, status_item);

  auto* size_item = new QTableWidgetItem(QStringLiteral("—"));
  size_item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
  queue_table_->setItem(row, kSizeColumn, size_item);

  auto* saved_item = new QTableWidgetItem(QStringLiteral("—"));
  saved_item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
  queue_table_->setItem(row, kSavedColumn, saved_item);
}

void MainWindow::removeSelected() {
  if (running_) {
    return;
  }
  QList<int> rows;
  for (const QModelIndex& index : queue_table_->selectionModel()->selectedRows()) {
    rows.append(index.row());
  }
  std::sort(rows.begin(), rows.end(), std::greater<int>());
  for (int row : rows) {
    queue_table_->removeRow(row);
  }
  updateQueueCount();
}

void MainWindow::clearQueue() {
  if (running_) {
    return;
  }
  queue_table_->setRowCount(0);
  updateQueueCount();
}

void MainWindow::startQueue() {
  if (running_ || queue_table_->rowCount() == 0) {
    return;
  }

  DesktopSettings settings;
  if (!buildSettings(&settings)) {
    return;
  }

  QList<DesktopJob> jobs;
  QStringList existing;
  for (int row = 0; row < queue_table_->rowCount(); ++row) {
    const QTableWidgetItem* file_item = queue_table_->item(row, kFileColumn);
    if (file_item == nullptr) {
      continue;
    }
    const QString input = file_item->data(Qt::UserRole).toString();
    const QString output = outputPathFor(input);
    if (output.isEmpty()) {
      showMessage(QStringLiteral("Invalid output"),
                  QStringLiteral("Could not build an output path for %1.").arg(input));
      return;
    }
    jobs.append(DesktopJob{input, output, taskFor(input)});
    if (QFileInfo::exists(output)) {
      existing.append(output);
    }
  }

  if (jobs.isEmpty()) {
    return;
  }

  if (!settings.overwrite && !existing.isEmpty()) {
    const auto reply = QMessageBox::question(
        this, QStringLiteral("Overwrite files?"),
        QStringLiteral("%1 output file(s) already exist. Overwrite them?").arg(existing.size()),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (reply != QMessageBox::Yes) {
      return;
    }
    settings.overwrite = true;
    overwrite_check_->setChecked(true);
  }

  for (const DesktopJob& job : jobs) {
    QDir().mkpath(QFileInfo(job.output_path).absolutePath());
  }

  for (int row = 0; row < queue_table_->rowCount(); ++row) {
    setStatus(row, QStringLiteral("Pending"), QColor(QStringLiteral("#6b7280")));
    if (QTableWidgetItem* size = queue_table_->item(row, kSizeColumn); size != nullptr) {
      size->setText(QStringLiteral("—"));
    }
    if (QTableWidgetItem* saved = queue_table_->item(row, kSavedColumn); saved != nullptr) {
      saved->setText(QStringLiteral("—"));
    }
  }

  cancel_requested_ = false;
  setRunning(true);
  progress_bar_->setValue(0);
  stage_label_->setText(QStringLiteral("Starting…"));
  current_label_->setText(jobs.size() == 1 ? QFileInfo(jobs.first().input_path).fileName()
                                           : QStringLiteral("%1 files queued").arg(jobs.size()));
  emit startWorkerQueue(jobs, settings);
}

void MainWindow::cancelQueue() {
  if (!running_ || cancel_requested_) {
    return;
  }
  cancel_requested_ = true;
  stage_label_->setText(QStringLiteral("Cancelling…"));
  cancel_button_->setEnabled(false);
  if (worker_ != nullptr) {
    worker_->requestCancel();
  }
}

void MainWindow::browseOutputDirectory() {
  const QString start = output_dir_edit_->text().trimmed().isEmpty()
                            ? QDir::homePath()
                            : output_dir_edit_->text().trimmed();
  const QString directory =
      QFileDialog::getExistingDirectory(this, QStringLiteral("Choose output folder"), start);
  if (!directory.isEmpty()) {
    output_dir_edit_->setText(directory);
  }
}

void MainWindow::browseCoverImage() {
  const QString filter =
      QStringLiteral("Images (*.png *.jpg *.jpeg *.webp *.bmp *.tif *.tiff *.avif);;All files (*)");
  const QString file = QFileDialog::getOpenFileName(this, QStringLiteral("Choose cover image"),
                                                    QDir::homePath(), filter);
  if (!file.isEmpty()) {
    cover_edit_->setText(file);
  }
}

void MainWindow::onTaskChanged(int index) {
  Q_UNUSED(index);
  const int value = task_combo_->currentData().toInt();
  const bool needs_cover = value == static_cast<int>(ZAIMA_TASK_AUDIO_TO_VIDEO);
  cover_edit_->setEnabled(needs_cover);
  cover_button_->setEnabled(needs_cover);

  switch (value) {
    case static_cast<int>(ZAIMA_TASK_IMAGE_PROCESS):
      setFormatForTask(ZAIMA_TASK_IMAGE_PROCESS);
      break;
    case static_cast<int>(ZAIMA_TASK_VIDEO_PROCESS):
      setFormatForTask(ZAIMA_TASK_VIDEO_PROCESS);
      break;
    case static_cast<int>(ZAIMA_TASK_AUDIO_PROCESS):
      setFormatForTask(ZAIMA_TASK_AUDIO_PROCESS);
      break;
    case static_cast<int>(ZAIMA_TASK_AUDIO_TO_VIDEO):
      setFormatForTask(ZAIMA_TASK_AUDIO_TO_VIDEO);
      break;
    default:
      break;
  }
}

void MainWindow::onPresetChanged(int index) {
  Q_UNUSED(index);
  const bool manual = preset_combo_->currentData().toInt() == static_cast<int>(ZAIMA_PRESET_NONE);
  quality_slider_->setEnabled(manual);
  quality_spin_->setEnabled(manual);
}

void MainWindow::onOutputModeChanged() {
  const bool same = same_dir_check_->isChecked();
  output_dir_edit_->setEnabled(!same);
  output_dir_button_->setEnabled(!same);
}

void MainWindow::onJobStarted(int index, const QString& output_path) {
  if (index < 0 || index >= queue_table_->rowCount()) {
    return;
  }
  setStatus(index, QStringLiteral("Running"), QColor(QStringLiteral("#2563eb")));
  if (QTableWidgetItem* file_item = queue_table_->item(index, kFileColumn); file_item != nullptr) {
    current_label_->setText(file_item->text());
    file_item->setToolTip(QStringLiteral("Input: %1\nOutput: %2")
                              .arg(file_item->data(Qt::UserRole).toString(), output_path));
  }
  progress_bar_->setValue(0);
  stage_label_->setText(QStringLiteral("Starting…"));
}

void MainWindow::onProgress(int index, int permille, const QString& stage) {
  if (index < 0 || index >= queue_table_->rowCount()) {
    return;
  }
  progress_bar_->setValue(std::clamp(permille, 0, 1000));
  if (!stage.isEmpty()) {
    QString text = stage;
    if (!text.isEmpty()) {
      text[0] = text[0].toUpper();
    }
    stage_label_->setText(text + QStringLiteral("…"));
  }
  if (QTableWidgetItem* item = queue_table_->item(index, kStatusColumn); item != nullptr) {
    item->setToolTip(QStringLiteral("%1%").arg(permille / 10.0, 0, 'f', 1));
  }
}

void MainWindow::onJobFinished(int index, int status, qint64 output_bytes, qint64 input_bytes) {
  if (index < 0 || index >= queue_table_->rowCount()) {
    return;
  }

  const auto zaima_status = static_cast<ZaimaStatus>(status);
  if (zaima_status == ZAIMA_OK) {
    setStatus(index, QStringLiteral("Done"), QColor(QStringLiteral("#15803d")));
  } else if (zaima_status == ZAIMA_ERR_CANCELLED) {
    setStatus(index, QStringLiteral("Cancelled"), QColor(QStringLiteral("#b45309")));
  } else {
    setStatus(index, QStringLiteral("Error"), QColor(QStringLiteral("#b91c1c")));
  }

  if (QTableWidgetItem* status_item = queue_table_->item(index, kStatusColumn);
      status_item != nullptr && zaima_status != ZAIMA_OK) {
    status_item->setToolTip(QString::fromUtf8(zaima_status_string(zaima_status)));
  }

  if (QTableWidgetItem* size_item = queue_table_->item(index, kSizeColumn); size_item != nullptr) {
    size_item->setText(zaima_status == ZAIMA_OK ? formatBytes(output_bytes) : QStringLiteral("—"));
  }

  if (QTableWidgetItem* saved_item = queue_table_->item(index, kSavedColumn);
      saved_item != nullptr) {
    if (zaima_status == ZAIMA_OK && output_bytes > 0 && input_bytes > 0) {
      const double saved =
          100.0 * (1.0 - static_cast<double>(output_bytes) / static_cast<double>(input_bytes));
      saved_item->setText(QStringLiteral("%1%").arg(saved, 0, 'f', 1));
      saved_item->setForeground(
          QColor(saved >= 0.0 ? QStringLiteral("#15803d") : QStringLiteral("#b45309")));
    } else {
      saved_item->setText(QStringLiteral("—"));
    }
  }
}

void MainWindow::onQueueFinished() {
  if (cancel_requested_) {
    for (int row = 0; row < queue_table_->rowCount(); ++row) {
      const QTableWidgetItem* item = queue_table_->item(row, kStatusColumn);
      if (item != nullptr && (item->text() == QStringLiteral("Pending") ||
                              item->text() == QStringLiteral("Running"))) {
        setStatus(row, QStringLiteral("Cancelled"), QColor(QStringLiteral("#b45309")));
      }
    }
    stage_label_->setText(QStringLiteral("Cancelled"));
  } else {
    progress_bar_->setValue(1000);
    stage_label_->setText(QStringLiteral("Queue finished"));
  }
  current_label_->setText(QStringLiteral("No active job"));
  setRunning(false);
  cancel_requested_ = false;

  int done = 0;
  int errors = 0;
  for (int row = 0; row < queue_table_->rowCount(); ++row) {
    const QTableWidgetItem* item = queue_table_->item(row, kStatusColumn);
    if (item == nullptr) {
      continue;
    }
    if (item->text() == QStringLiteral("Done")) {
      ++done;
    } else if (item->text() == QStringLiteral("Error")) {
      ++errors;
    }
  }
  statusBar()->showMessage(QStringLiteral("Finished · %1 done · %2 error(s)").arg(done).arg(errors),
                           8000);
}

void MainWindow::setRunning(bool running) {
  running_ = running;
  if (settings_panel_ != nullptr) {
    settings_panel_->setEnabled(!running);
  }
  add_button_->setEnabled(!running);
  remove_button_->setEnabled(!running);
  clear_button_->setEnabled(!running);
  start_button_->setEnabled(!running && queue_table_->rowCount() > 0);
  cancel_button_->setEnabled(running);
}

bool MainWindow::buildSettings(DesktopSettings* settings) {
  DesktopSettings result;
  result.preset = static_cast<ZaimaCompressionPreset>(preset_combo_->currentData().toInt());
  result.exec_mode = eco_check_->isChecked() ? ZAIMA_EXEC_ECO_CPU : ZAIMA_EXEC_AUTO;
  result.accel_mode = static_cast<ZaimaAccelMode>(accel_combo_->currentData().toInt());
  result.quality = quality_spin_->value();
  result.target_width = static_cast<quint32>(width_spin_->value());
  result.target_height = static_cast<quint32>(height_spin_->value());
  result.overwrite = overwrite_check_->isChecked();
  result.stream_copy = stream_copy_check_->isChecked();

  QString error;
  const std::optional<quint64> target = parseTargetSize(target_size_edit_->text(), &error);
  if (!target.has_value()) {
    showMessage(QStringLiteral("Invalid target size"), error);
    return false;
  }
  result.target_size_bytes = *target;

  if (!same_dir_check_->isChecked()) {
    const QString directory = output_dir_edit_->text().trimmed();
    if (directory.isEmpty()) {
      showMessage(QStringLiteral("Output folder required"),
                  QStringLiteral("Choose an output folder or enable Same folder as input."));
      return false;
    }
    if (!QFileInfo(directory).isDir() && !QDir().mkpath(directory)) {
      showMessage(QStringLiteral("Output folder unavailable"),
                  QStringLiteral("Could not create %1.").arg(directory));
      return false;
    }
  }

  const int task = task_combo_->currentData().toInt();
  if (task == static_cast<int>(ZAIMA_TASK_AUDIO_TO_VIDEO)) {
    const QString extension = format_combo_->currentData().toString();
    if (extension != QStringLiteral(".mp4") && extension != QStringLiteral(".mkv") &&
        extension != QStringLiteral(".webm")) {
      showMessage(QStringLiteral("Video container required"),
                  QStringLiteral("Audio + Cover → Video needs .mp4, .mkv or .webm output."));
      return false;
    }
    const QString cover = cover_edit_->text().trimmed();
    if (cover.isEmpty() || !QFileInfo(cover).isFile()) {
      showMessage(QStringLiteral("Cover image required"),
                  QStringLiteral("Choose an existing cover image for Audio + Cover → Video."));
      return false;
    }
    result.cover_image_path = cover;
  }

  *settings = result;
  return true;
}

QString MainWindow::outputPathFor(const QString& input) const {
  const QFileInfo input_info(input);
  const QString directory =
      same_dir_check_->isChecked() ? input_info.absolutePath() : output_dir_edit_->text().trimmed();
  const QString extension = format_combo_->currentData().toString();
  if (directory.isEmpty() || extension.isEmpty()) {
    return {};
  }

  const QString base = input_info.completeBaseName();
  QString candidate = QDir(directory).filePath(base + extension);
  if (QFileInfo(candidate).absoluteFilePath() == input_info.absoluteFilePath()) {
    candidate = QDir(directory).filePath(base + QStringLiteral("-zaima") + extension);
  }
  return QDir::cleanPath(candidate);
}

ZaimaTaskType MainWindow::taskFor(const QString& input) const {
  const int forced = task_combo_->currentData().toInt();
  if (forced != 0) {
    return static_cast<ZaimaTaskType>(forced);
  }

  const QString suffix = QFileInfo(input).suffix().toLower();
  if (imageExtensions().contains(suffix)) {
    return ZAIMA_TASK_IMAGE_PROCESS;
  }
  if (audioExtensions().contains(suffix)) {
    return ZAIMA_TASK_AUDIO_PROCESS;
  }
  return ZAIMA_TASK_VIDEO_PROCESS;
}

void MainWindow::setStatus(int row, const QString& text, const QColor& color) {
  if (row < 0 || row >= queue_table_->rowCount()) {
    return;
  }
  QTableWidgetItem* item = queue_table_->item(row, kStatusColumn);
  if (item == nullptr) {
    return;
  }
  item->setText(text);
  item->setForeground(color);
  QFont font = item->font();
  font.setBold(text == QStringLiteral("Running"));
  item->setFont(font);
}

void MainWindow::updateQueueCount() {
  const int count = queue_table_->rowCount();
  queue_count_label_->setText(
      QStringLiteral("%1 file%2").arg(count).arg(count == 1 ? QString() : QStringLiteral("s")));
  start_button_->setEnabled(!running_ && count > 0);
}

void MainWindow::setFormatForTask(ZaimaTaskType task) {
  QString extension;
  switch (task) {
    case ZAIMA_TASK_IMAGE_PROCESS:
      extension = QStringLiteral(".webp");
      break;
    case ZAIMA_TASK_VIDEO_PROCESS:
    case ZAIMA_TASK_AUDIO_TO_VIDEO:
      extension = QStringLiteral(".mp4");
      break;
    case ZAIMA_TASK_AUDIO_PROCESS:
      extension = QStringLiteral(".mp3");
      break;
  }
  const int index = format_combo_->findData(extension);
  if (index >= 0) {
    format_combo_->setCurrentIndex(index);
  }
}

void MainWindow::showMessage(const QString& title, const QString& text) {
  QMessageBox::warning(this, title, text);
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event) {
  if (!running_ && event->mimeData()->hasUrls()) {
    event->acceptProposedAction();
  }
}

void MainWindow::dropEvent(QDropEvent* event) {
  if (running_ || !event->mimeData()->hasUrls()) {
    return;
  }
  QStringList paths;
  for (const QUrl& url : event->mimeData()->urls()) {
    if (url.isLocalFile()) {
      paths.append(url.toLocalFile());
    }
  }
  addPaths(paths);
  event->acceptProposedAction();
}

void MainWindow::closeEvent(QCloseEvent* event) {
  if (running_) {
    const auto reply =
        QMessageBox::question(this, QStringLiteral("Conversion running"),
                              QStringLiteral("A conversion is still running. Cancel it and quit?"),
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (reply != QMessageBox::Yes) {
      event->ignore();
      return;
    }
    cancelQueue();
  }
  event->accept();
}
