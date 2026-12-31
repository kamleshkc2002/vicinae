// Include the production callbacks to replay exact orderings against both revisions.
#include "cosmic.cpp"
#include <QElapsedTimer>
#include <QEventLoop>
#include <QPainter>
#include <QRasterWindow>
#include <QThread>
#include <iostream>

using Manager = Cosmic::WindowManager;
using Win = Cosmic::Window;

template <typename Predicate> bool until(Predicate ready) {
  QElapsedTimer timer;
  timer.start();
  while (!ready() && timer.elapsed() < 2500) {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    QThread::msleep(5);
  }
  return ready();
}

class Panel : public QRasterWindow {
public:
  explicit Panel(const QString &name) {
    setTitle(name);
    resize(350, 220);
  }
  void paintEvent(QPaintEvent *) override {
    QPainter painter(this);
    painter.fillRect(QRect(0, 0, width(), height()), QColor("#243443"));
    painter.setPen(Qt::white);
    painter.drawText(QRect(0, 0, width(), height()), Qt::AlignCenter, title());
  }
};

struct Trace {
  Manager &wm;
  Win *a;
  Win *b;
  std::string focus;
  int updates = 0;
  char current() const {
    auto f = wm.getFocusedWindowSync();
    return !f ? '-' : f.get() == a ? 'A' : f.get() == b ? 'B' : '?';
  }
  void connectSignals() {
    QObject::connect(&wm, &Manager::focusChanged, &wm, [this] { focus += current(); });
    QObject::connect(&wm, &Manager::windowsChanged, &wm, [this] { ++updates; });
  }
  void clear() {
    focus.clear();
    updates = 0;
  }
};

int live() {
  if (!qEnvironmentVariableIsSet("PRIVATE_COSMIC_TEST")) return 2;
  Panel a("Probe A"), b("Probe B");
  Manager wm;
  wm.start();
  if (!wm.ping()) return 2;
  auto titled = [&](QString name) -> Win * {
    for (auto &w : wm.listWindowsSync())
      if (w->title() == name) return dynamic_cast<Win *>(w.get());
    return nullptr;
  };
  a.show();
  if (!until([&] { return titled(a.title()) && titled(a.title())->isActivated(); })) {
    std::cerr << "No active A\n";
    return 2;
  }
  b.show();
  if (!until([&] {
        return titled(b.title()) && titled(b.title())->isActivated() && !titled(a.title())->isActivated();
      })) {
    std::cerr << "No active B\n";
    return 2;
  }
  Trace trace{wm, titled(a.title()), titled(b.title())};
  trace.connectSignals();
  bool ok = true;
  for (char target : {'A', 'B'}) {
    trace.clear();
    char from = trace.current();
    wm.focusWindowSync(target == 'A' ? *trace.a : *trace.b);
    const bool landed = until(
        [&] { return trace.current() == target && !trace.a->isActivated() != !trace.b->isActivated(); });
    bool pass = landed && trace.focus == std::string(1, target);
    std::cout << from << " -> " << target << "    focusChanged: " << trace.focus << "    "
              << (pass ? "PASS" : "FAIL") << std::endl;
    ok &= pass;
  }
  b.close();
  bool closed = until([&] { return !titled(b.title()) && trace.current() == 'A'; });
  std::cout << "Close B, focus returns to A: " << (closed ? "PASS" : "FAIL") << std::endl;
  return ok && closed ? 0 : 1;
}

int main(int argc, char **argv) {
  QGuiApplication app(argc, argv);
  if (app.arguments().contains("--private")) return live();
  Manager wm;
  wm.start();
  if (!wm.ping() || !until([&] { return wm.getFocusedWindowSync() != nullptr; })) {
    std::cerr << "No focused COSMIC toplevel\n";
    return 2;
  }
  auto windows = wm.listWindowsSync();
  if (windows.size() < 2) return 2;
  std::cout << "Qt " << qVersion() << "  |  native COSMIC: initial focus detected\n";
  // Only local state below: no activate/close requests or new surfaces on the host.
  auto state = [](Win *w, bool active, bool fullscreen = false) {
    std::array<uint32_t, 2> values{};
    size_t n = 0;
    if (active) values[n++] = 2;
    if (fullscreen) values[n++] = 3;
    wl_array array{n * sizeof(uint32_t), sizeof(values), values.data()};
    COSMIC_TOPLEVEL_LISTENER.state(w, w->cosmicHandle(), &array);
    EXT_TOPLEVEL_LISTENER.done(w, nullptr);
  };
  auto done = [&] { COSMIC_INFO_LISTENER.done(&wm, nullptr); };
  auto *a = dynamic_cast<Win *>(windows[0].get());
  auto *b = dynamic_cast<Win *>(windows[1].get());
  Trace t{wm, a, b};
  for (auto &win : windows)
    state(dynamic_cast<Win *>(win.get()), win.get() == a);
  done();
  t.connectSignals();
  bool ok = true;
  auto check = [&](const char *name, bool pass) {
    std::cout << (pass ? "PASS  " : "FAIL  ") << name << '\n';
    ok &= pass;
  };
  for (bool gainFirst : {false, true}) {
    state(a, true);
    state(b, false);
    done();
    t.clear();
    if (gainFirst) {
      state(b, true);
      state(a, false);
    } else {
      state(a, false);
      state(b, true);
    }
    const bool stable = t.current() == 'A' && t.focus.empty() && t.updates == 0;
    done();
    std::cout << (gainFirst ? "Gain first" : "Loss first") << "    focus: " << t.focus
              << "    windowsChanged: " << t.updates << '\n';
    check("A until info.done, then B exactly once",
          stable && t.focus == "B" && t.current() == 'B' && t.updates == 1);
  }
  t.clear();
  state(b, true, true);
  bool staged = !b->fullScreen();
  done();
  check("Fullscreen only: one refresh, no focus event",
        staged && b->fullScreen() && t.focus.empty() && t.updates == 1);
  t.clear();
  state(b, false);
  state(b, true, true);
  done();
  done();
  check("Reverted state and empty batch: no focus event", t.focus.empty() && t.current() == 'B');
  t.clear();
  state(b, false);
  done();
  check("Real focus loss: one null event", t.focus == "-" && t.current() == '-');
  t.clear();
  EXT_TOPLEVEL_LISTENER.title(a, nullptr, "changed");
  EXT_TOPLEVEL_LISTENER.done(a, nullptr);
  check("Metadata-only refresh", t.updates == 1 && a->title() == "changed");
  t.clear();
  state(b, true);
  EXT_TOPLEVEL_LISTENER.closed(b, nullptr);
  done();
  check("Closed before info.done: no stale activation",
        t.focus.empty() && t.current() == '-' && wm.listWindowsSync().size() + 1 == windows.size());
  return ok ? 0 : 1;
}
