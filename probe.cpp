#include <QGuiApplication>
#include <iostream>
#include <string_view>
#include <wayland-client.h>
#include "wayland.hpp"

struct Globals {
  bool wlr = false;
  bool cosmic = false;
};

int main(int argc, char **argv) {
  QGuiApplication app(argc, argv);
  auto *native = app.nativeInterface<QNativeInterface::QWaylandApplication>();
  if (!native) return 2;
  Globals globals;
  constexpr wl_registry_listener LISTENER{
      [](void *data, wl_registry *, uint32_t, const char *name, uint32_t) {
        auto &seen = *static_cast<Globals *>(data);
        seen.wlr |= std::string_view(name) == "zwlr_foreign_toplevel_manager_v1";
        seen.cosmic |= std::string_view(name) == "zcosmic_toplevel_manager_v1";
      },
      [](void *, wl_registry *, uint32_t) {}};
  auto *registry = wl_display_get_registry(native->display());
  wl_registry_add_listener(registry, &LISTENER, &globals);
  if (wl_display_roundtrip(native->display()) < 0) return 2;
  wl_registry_destroy(registry);

  WaylandWindowManager manager;
  const AbstractWindowManager &wm = manager;
  if (!wm.isActivatable()) return 2;
  manager.start();
  const bool tracking = wm.supportsFocusTracking();
  const bool handoff = wm.supportsFocusHandoffDetection();
  std::cout << std::boolalpha
            << "Qt " << qVersion() << "  |  backend: " << wm.id().toStdString()
            << "  |  XDG_CURRENT_DESKTOP=" << qgetenv("XDG_CURRENT_DESKTOP").constData() << '\n'
            << "zcosmic_toplevel_manager_v1        " << globals.cosmic << '\n'
            << "zwlr_foreign_toplevel_manager_v1   " << globals.wlr << '\n'
            << "ping()                            " << wm.ping() << '\n'
            << "supportsFocusTracking()           " << tracking << '\n'
            << "supportsFocusHandoffDetection()   " << handoff << '\n';
  if (globals.wlr) std::cout << "focused window detected           " << bool(wm.getFocusedWindowSync()) << '\n';
  const bool pass = wm.ping() == globals.wlr && tracking == globals.wlr && handoff == globals.wlr;
  std::cout << (pass ? "PASS" : "FAIL") << "  |  focus capabilities match the Wayland registry\n";
  return pass ? 0 : 1;
}
