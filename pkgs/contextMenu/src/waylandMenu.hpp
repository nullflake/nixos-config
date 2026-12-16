#pragma once

#include "menuConfig.hpp"

#include <memory>

#include <gio/gio.h>

struct wl_display;

class WaylandMenu {
public:
    WaylandMenu(wl_display* display, std::vector<MenuItem> items, std::filesystem::path palettePath);
    ~WaylandMenu();

    bool prepare(bool waitForOutputs);
    bool start(GApplication* application);
    void openKeyboard();
    bool failed() const;

private:
    struct State;
    std::unique_ptr<State> state;
};
