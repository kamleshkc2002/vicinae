#include <QDBusConnectionInterface>
#include <QDBusServiceWatcher>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QProcess>
#include <QThread>
#include <iostream>
#include "services/tray-host/tray-host.hpp"
#include "services/tray/tray-service.hpp"

constexpr auto NAME = "org.kde.StatusNotifierWatcher";

template <class Predicate> bool until(Predicate done, int ms = 3000) {
  QElapsedTimer clock;
  clock.start();
  while (!done() && clock.elapsed() < ms) {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    QThread::msleep(5);
  }
  return done();
}
void settle(int ms) {
  until([] { return false; }, ms);
}

int main(int argc, char **argv) {
  if (!qEnvironmentVariableIsSet("PRIVATE_TRAY_TEST")) return 2;
  QGuiApplication app(argc, argv);
  auto mode = app.arguments().value(1);
  auto bus = QDBusConnection::sessionBus();
  auto *iface = bus.interface();
  if (!iface || !bus.isConnected() || iface->isServiceRegistered(NAME)) return 2;
  auto owner = [&] { return iface->serviceOwner(NAME).value(); };
  QDBusServiceWatcher monitor(NAME, bus, QDBusServiceWatcher::WatchForOwnerChange);
  int claims = 0;
  QObject::connect(&monitor, &QDBusServiceWatcher::serviceOwnerChanged, [&](auto, auto, QString next) {
    if (next == bus.baseService()) ++claims;
  });
  QProcess cosmic;
  auto start = [&] {
    cosmic.start("cosmic-applet-status-area", {"--status-notifier-watcher"});
    if (!cosmic.waitForStarted() ||
        !until(
            [&] { return iface->servicePid(NAME).value() == cosmic.processId() && cosmic.processId() != 0; },
            7000)) {
      std::cerr << "COSMIC failed to acquire watcher: " << cosmic.readAllStandardError().constData();
      return false;
    }
    return true;
  };
  auto stop = [&] {
    cosmic.terminate();
    cosmic.waitForFinished();
  };
  if (mode == "early" && !start()) return 2;
  auto host = createTrayHost();
  auto tray = createTrayService();
  tray->show();
  if (mode == "stay") return app.exec();
  auto registered = [&] {
    auto items = host->items();
    return host->isAvailable() && items.size() == 1 && items.front().id == "vicinae" &&
           items.front().status == TrayItem::Status::Active;
  };
  bool toggled = false;
  QObject::connect(tray.get(), &TrayService::toggleRequested, [&] { toggled = true; });
  auto check = [&] {
    if (!until(registered)) return false;
    toggled = false;
    host->activate(host->items().front());
    return until([&] { return toggled; });
  };
  std::cout << "XDG_CURRENT_DESKTOP=" << qgetenv("XDG_CURRENT_DESKTOP").constData() << "  |  "
            << mode.toStdString() << std::endl;
  if (mode == "late" || mode == "fallback") {
    settle(3650);
    auto name = owner();
    std::cout << "After 3.65 s, watcher owner: "
              << (name.isEmpty()              ? "none"
                  : name == bus.baseService() ? "Vicinae"
                                              : "other")
              << std::endl;
    if (mode == "fallback") {
      bool ok = name == bus.baseService() && check() && claims == 1;
      std::cout << (ok ? "PASS" : "FAIL") << "  |  fallback watcher and tray activation" << std::endl;
      return ok ? 0 : 1;
    }
    if (!start()) return 2;
  }
  if (!check()) {
    std::cerr << "tray item or activation missing\n";
    stop();
    return 2;
  }
  std::cout << "COSMIC owns watcher; tray items: " << host->items().size() << "; activation: OK\n";
  stop();
  if (!until([&] { return !host->isAvailable() && host->items().empty(); })) return 2;
  settle(3650);
  if (!owner().isEmpty() || !start() || !check()) {
    std::cerr << "watcher restart failed\n";
    return 2;
  }
  stop();
  std::cout << "Watcher restart: reconnected; Vicinae claims: " << claims << '\n';
  std::cout << (claims == 0 ? "PASS" : "FAIL") << "  |  COSMIC is the only watcher owner" << std::endl;
  return claims == 0 ? 0 : 1;
}
