#include "DesktopTypes.h"
#include "MainWindow.h"

#include <QApplication>
#include <QList>
#include <QStringList>
#include <QTimer>
#include <cstdio>
#include <cstring>
#include <zaima/zaima.h>

int main(int argc, char** argv) {
  for (int index = 1; index < argc; ++index) {
    if (std::strcmp(argv[index], "--version") == 0) {
      std::printf("zaima-desktop %s\n", zaima_get_version());
      return 0;
    }
  }

  QApplication app(argc, argv);
  QApplication::setApplicationName(QStringLiteral("Zaima"));
  QApplication::setApplicationDisplayName(QStringLiteral("Zaima"));
  QApplication::setApplicationVersion(QString::fromUtf8(zaima_get_version()));
  QApplication::setOrganizationName(QStringLiteral("Zaima"));

  qRegisterMetaType<DesktopJob>("DesktopJob");
  qRegisterMetaType<QList<DesktopJob>>("QList<DesktopJob>");
  qRegisterMetaType<DesktopSettings>("DesktopSettings");

  const QStringList arguments = QApplication::arguments();
  const bool smoke_test = arguments.contains(QStringLiteral("--smoke-test"));
  if (smoke_test) {
    ZaimaSystemCaps caps{};
    if (zaima_get_system_caps(&caps) != ZAIMA_OK) {
      return 2;
    }
  }

  MainWindow window;
  window.show();

  if (smoke_test) {
    QTimer::singleShot(300, &app, &QCoreApplication::quit);
  }
  return app.exec();
}
