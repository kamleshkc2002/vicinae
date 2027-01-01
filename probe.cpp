#include <QApplication>
#include <QClipboard>
#include <QElapsedTimer>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QProcess>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>
#include <iostream>
#include "cosmic.hpp"
#include "wayland-paste.hpp"

// Keep the real focus filtering and polling code, with only the service dependencies it needs.
namespace Omnicast {
const QString APP_ID = "vicinae";
}
class WindowManager {
public:
  std::unique_ptr<AbstractWindowManager> m_provider = std::make_unique<Cosmic::WindowManager>();
  AbstractWindowManager *provider() const;
  AbstractWindowManager::WindowPtr focusedForeignWindow() const;
};
#include "focus.inc"

class PasteService : public QObject {
public:
  static constexpr auto PASTE_TARGET_PROPERTY = "vicinaePasteTarget";
  enum class Target { FocusHandoff, CurrentFocus };
  WindowManager m_wm;
  QTimer m_focusPollTimer;
  Target m_target = Target::FocusHandoff;
  bool m_hasPendingPaste = true;
  int m_focusPollCount = 0;
  WaylandKeymap keymap;
  VirtualKeyboardPaster keyboard{keymap};
  QElapsedTimer clock;
  qint64 sent = -1;
  void beginPaste();
  void waitForFocusAndPaste();
  void executePaste() {
    if (!m_hasPendingPaste) return;
    m_hasPendingPaste = false;
    sent = clock.elapsed();
    if (!keyboard.paste(false)) qFatal("virtual keyboard failed");
  }
};
#include "timing.inc"

constexpr auto TEXT = "Clipboard test 42";
struct Panel : QWidget {
  QLineEdit field;
  Panel(const QString &name, const QString &caption) {
    setWindowTitle(name);
    setFixedSize(520, 156);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(24, 16, 24, 20);
    layout->addWidget(new QLabel(name));
    layout->addWidget(new QLabel(caption));
    layout->addWidget(&field);
    field.setPlaceholderText("Empty");
    setStyleSheet("QWidget {background: #152435; color: #e5edf4; font: 17px 'DejaVu Sans';} QLabel:first "
                  "{color:#74dfc7;} QLineEdit {background:#24384e; border:1px solid #8aafce; "
                  "border-radius:5px; padding:8px; color:#8ef1cc; font-size:21px;}");
    field.setFocus();
  }
};

// Software-rendered compositor startup may take several seconds before the first info.done.
template <class Predicate> bool until(Predicate ready, int limit = 15000) {
  QElapsedTimer clock;
  clock.start();
  while (!ready() && clock.elapsed() < limit) {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    QThread::msleep(2);
  }
  return ready();
}

int main(int argc, char **argv) {
  const auto mode = qgetenv("PRIVATE_PROBE");
  if ((mode != "cosmic" && mode != "sway") || !qgetenv("XDG_RUNTIME_DIR").contains("/private-session."))
    return 2;
  QApplication app(argc, argv);
  const auto args = app.arguments();
  if (args.size() != 4) return 2;
  const bool target = args[1] == "target";
  const auto prefix = args[2];
  const int delay = args[3].toInt();
  const auto label = prefix.section('/', -1) + "  |  hold " + QString::number(delay) + " ms";
  app.setDesktopFileName(target ? "probe-editor" : "vicinae");
  app.setApplicationName(app.desktopFileName());
  if (target) {
    Panel editor("Target  /  separate Qt editor", label);
    editor.show();
    if (!until([&] { return editor.field.hasFocus(); })) return 2;
    std::cout << "ready" << std::endl;
    if (!until([&] { return !editor.field.hasFocus(); })) return 2;
    if (!until([&] { return editor.field.hasFocus(); }, 10000)) return 2;
    until([&] { return !editor.field.text().isEmpty(); }, 2200);
    if (!editor.grab().save(prefix + "-editor.png")) return 2;
    std::cout << "target=[" << editor.field.text().toStdString() << "]" << std::endl;
    return editor.field.text() == TEXT ? 0 : 1;
  }
  PasteService paste;
  auto *wm = paste.m_wm.provider();
  wm->start();
  const bool control = mode == "sway";
  if (!wm->isActivatable() || wm->ping() == control) {
    std::cerr << "unexpected compositor\n";
    return 2;
  }
  std::cout << label.toStdString() << " | tracking=" << wm->supportsFocusTracking()
            << " handoff=" << wm->supportsFocusHandoffDetection() << std::endl;
  if (control && (wm->supportsFocusTracking() || wm->supportsFocusHandoffDetection())) return 1;
  QProcess editor;
  editor.setProcessChannelMode(QProcess::ForwardedErrorChannel);
  editor.start(app.applicationFilePath(), {"target", prefix, args[3]});
  if (!until([&] { return editor.canReadLine() && (control || paste.m_wm.focusedForeignWindow()); })) {
    std::cerr << "editor not ready\n";
    return 2;
  }
  editor.readLine();
  Panel launcher("Source  /  launcher test window", label);
  launcher.show();
  if (!until([&] {
        auto f = wm->getFocusedWindowSync();
        return launcher.field.hasFocus() && (control || (f && isOwnWindow(*f)));
      })) {
    std::cerr << "launcher did not gain focus\n";
    return 2;
  }
  if (!paste.keyboard.isSupported()) {
    std::cerr << "no virtual keyboard or keymap\n";
    return 2;
  }
  // Give Qt a keyboard serial for Sway's wl_data_device.set_selection. wtype only
  // maps the listed keys; include v in the map, but stop the process before it types it.
  QProcess input;
  if (control) {
    input.start("wtype", {"-k", "F8", "-s", "30000", "-k", "v"});
    if (!input.waitForStarted()) return 2;
    QElapsedTimer serial;
    serial.start();
    until([&] { return serial.elapsed() >= 150; });
    input.terminate();
    input.waitForFinished();
  }
  app.clipboard()->setText(TEXT);
  if (!app.clipboard()->ownsClipboard()) {
    std::cerr << "no clipboard ownership\n";
    return 2;
  }
  paste.m_focusPollTimer.setInterval(FOCUS_POLL_INTERVAL_MS);
  QObject::connect(&paste.m_focusPollTimer, &QTimer::timeout, &paste, &PasteService::waitForFocusAndPaste);
  paste.clock.start();
  paste.beginPaste();
  if (delay < 0) {
    bool dropped = until([&] { return !paste.m_hasPendingPaste; }, 7200) && paste.sent < 0 &&
                   launcher.field.text().isEmpty();
    std::cout << "No handoff: " << (dropped ? "dropped without key injection" : "unexpected paste")
              << std::endl;
    editor.terminate();
    editor.waitForFinished();
    return dropped ? 0 : 1;
  }
  until([&] { return paste.clock.elapsed() >= delay; });
  if (!launcher.grab().save(prefix + "-source.png")) return 2;
  auto hidden = paste.clock.elapsed();
  launcher.hide();
  if (!until([&] { return editor.state() == QProcess::NotRunning; }, 8000)) return 2;
  std::cout << "hidden=" << hidden << "ms  Ctrl+V=" << paste.sent << "ms  source=["
            << launcher.field.text().toStdString() << "]  " << editor.readAllStandardOutput().constData()
            << std::flush;
  if (editor.exitCode() == 2 || editor.exitStatus() != QProcess::NormalExit) return 2;
  if (delay > 0 && !wm->supportsFocusHandoffDetection()) {
    return paste.sent >= 0 && paste.sent < hidden && launcher.field.text() == TEXT && editor.exitCode() == 1
               ? 1
               : 2;
  }
  return editor.exitCode() == 0 && launcher.field.text().isEmpty() && paste.sent >= hidden ? 0 : 1;
}
