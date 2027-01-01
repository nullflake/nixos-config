#include "waylandMenu.hpp"

#include "cursorShape.h"
#include "fractionalScale.h"
#include "layerShell.h"
#include "viewporter.h"
#include "xdgShell.h"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <list>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

#include <linux/input-event-codes.h>
#include <pango/pangocairo.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

namespace {
constexpr int rowHeight = 36;
constexpr int padding = 8;
constexpr int inset = 14;
constexpr int fontSize = 14;
constexpr int scaleUnits = 120;
constexpr int mainMenuWidth = 184;
constexpr int sideMenuWidth = 352;
constexpr int headingHeight = 34;
constexpr int countryInputHeight = 36;
constexpr int countryInputTop = padding + headingHeight;
constexpr int maxRows = 14;
constexpr int countryRunWidth = 76;
constexpr int stepButtonWidth = 34;
constexpr int stepValueWidth = 88;
constexpr int stepControlWidth = 2 * stepButtonWidth + stepValueWidth;
constexpr int maxPendingSteps = 100;
// Corner radii by role: the menu, its rows and fields, and the parts inside a row.
constexpr double surfaceRadius = 10;
constexpr double controlRadius = 6;
constexpr double detailRadius = 4;

struct Pixels {
    wl_buffer* buffer = nullptr;
    void* data = MAP_FAILED;
    std::size_t bytes = 0;
    int stride = 0;

    ~Pixels() {
        if (buffer) wl_buffer_destroy(buffer);
        if (data != MAP_FAILED) munmap(data, bytes);
    }

    static std::unique_ptr<Pixels> create(wl_shm* shm, int width, int height) {
        auto pixels = std::make_unique<Pixels>();
        pixels->stride = cairo_format_stride_for_width(CAIRO_FORMAT_ARGB32, width);
        if (pixels->stride <= 0 || height <= 0 || height > INT32_MAX / pixels->stride) return {};
        pixels->bytes = static_cast<std::size_t>(pixels->stride) * height;

        const int fd = memfd_create("context-menu", MFD_CLOEXEC);
        if (fd < 0) return {};
        if (ftruncate(fd, pixels->bytes) == 0) {
            pixels->data = mmap(nullptr, pixels->bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            if (pixels->data != MAP_FAILED) {
                auto* pool = wl_shm_create_pool(shm, fd, static_cast<int>(pixels->bytes));
                if (pool) {
                    pixels->buffer = wl_shm_pool_create_buffer(
                        pool, 0, width, height, pixels->stride, WL_SHM_FORMAT_ARGB8888);
                    wl_shm_pool_destroy(pool);
                }
            }
        }
        close(fd);
        if (!pixels->buffer) return {};
        return pixels;
    }
};

std::vector<const char*> commandArgs(const std::vector<std::string>& arguments) {
    std::vector<const char*> argv;
    argv.reserve(arguments.size() + 1);
    for (const auto& arg : arguments) argv.push_back(arg.c_str());
    argv.push_back(nullptr);
    return argv;
}

void color(cairo_t* paint, std::uint32_t rgb, double alpha = 1) {
    cairo_set_source_rgba(paint, ((rgb >> 16) & 255) / 255.0, ((rgb >> 8) & 255) / 255.0,
                          (rgb & 255) / 255.0, alpha);
}

void roundedRectangle(cairo_t* paint, double x, double y, double width, double height, double radius) {
    radius = std::clamp(radius, 0.0, std::max(0.0, std::min(width, height) / 2));
    const double right = x + width;
    const double bottom = y + height;
    cairo_new_sub_path(paint);
    cairo_arc(paint, right - radius, y + radius, radius, -G_PI / 2, 0);
    cairo_arc(paint, right - radius, bottom - radius, radius, 0, G_PI / 2);
    cairo_arc(paint, x + radius, bottom - radius, radius, G_PI / 2, G_PI);
    cairo_arc(paint, x + radius, y + radius, radius, G_PI, 1.5 * G_PI);
    cairo_close_path(paint);
}

struct StatusProvider {
    std::vector<std::string> arguments;
    int interval = 0;
    std::optional<MenuStatus> values = {};
    bool pending = false;
    bool outdated = false;
    gint64 nextQuery = 0;
};

// Steps requested while the command runs are sent together in its next call.
struct Adjustment {
    std::vector<std::string> arguments;
    int step;
    int minimum;
    int maximum;
    int pending = 0;
    std::optional<int> entered = {};
    bool reapply = false;
    bool running = false;

    bool waiting() const { return pending || entered || reapply; }
};

struct ActionRow {
    MenuItem item;
    std::size_t group;
    std::optional<std::size_t> provider;
    bool sectionHeading = false;
    std::shared_ptr<Adjustment> adjustment = {};

    bool visible(const std::optional<MenuStatus>& values) const {
        const auto& [key, expected] = *item.visibleWhen;
        if (!values) return false;
        const auto actual = values->find(key);
        return actual != values->end() && actual->second == expected;
    }
};

struct MenuPage {
    std::uint64_t id;
    std::string title;
    bool selectInitially;
    std::string message = "No actions available";
    std::vector<ActionRow> actions;
    std::vector<StatusProvider> providers;
    std::vector<std::size_t> results;
    std::vector<std::size_t> conditionalRows;
    std::size_t filter = 0;
    std::size_t first = 0;
    std::optional<std::size_t> selected;

    MenuPage(std::uint64_t pageId, bool withKeyboard, std::string name = {})
        : id(pageId), title(std::move(name)), selectInitially(withKeyboard) {}

    void collect(const MenuItem& item, std::size_t group, std::optional<std::size_t> provider, bool section) {
        if (item.kind != MenuItem::Kind::submenu) {
            actions.push_back({item, group, provider});
            if (item.kind == MenuItem::Kind::adjust) {
                actions.back().adjustment = std::make_shared<Adjustment>(item.arguments, item.step, item.minimum, item.maximum);
            }
            return;
        }
        if (!item.statusSource.empty()) {
            provider = providers.size();
            providers.push_back(StatusProvider{item.statusSource, item.statusInterval});
        }
        if (section && !item.children.empty()) {
            MenuItem heading;
            heading.label = item.label;
            actions.push_back({std::move(heading), group, std::nullopt, true});
        }
        for (const auto& child : item.children) collect(child, group, provider, true);
    }

    void load(const std::vector<MenuItem>& entries) {
        std::size_t nextGroup = 1;
        for (const auto& item : entries) {
            std::size_t group = 0;
            if (title.empty() && item.kind == MenuItem::Kind::submenu) {
                group = nextGroup++;
                MenuItem category;
                category.kind = MenuItem::Kind::submenu;
                category.label = item.label;
                actions.push_back({std::move(category), group, std::nullopt});
            }
            collect(item, group, std::nullopt, !title.empty());
        }
        message = "No actions available";
        filterActions(selectInitially);
    }

    void filterActions(bool selectFirst = false) {
        const auto previous = selected ? std::optional{results[*selected]} : std::nullopt;
        results.clear();
        conditionalRows.clear();
        selected.reset();
        first = 0;
        for (std::size_t index = 0; index < actions.size(); ++index) {
            const auto& row = actions[index];
            const bool category = row.item.kind == MenuItem::Kind::submenu;
            if (category ? filter != 0 : row.group != filter) continue;
            if (row.item.visibleWhen) {
                conditionalRows.push_back(index);
                if (!row.visible(providers[*row.provider].values)) continue;
            }
            results.push_back(index);
        }
        if (!previous && !selectFirst) return;
        for (std::size_t row = 0; row < results.size(); ++row) {
            const auto index = results[row];
            if (actions[index].item.kind != MenuItem::Kind::disabled && (!selected || previous == index)) selected = row;
        }
    }
};

void drawText(cairo_t* paint, PangoLayout* layout, const std::string& text, double x, double y,
              int width, int height, PangoAlignment alignment = PANGO_ALIGN_LEFT) {
    pango_layout_set_alignment(layout, alignment);
    pango_layout_set_width(layout, std::max(1, width) * PANGO_SCALE);
    pango_layout_set_text(layout, text.c_str(), -1);
    PangoRectangle logical;
    pango_layout_get_extents(layout, nullptr, &logical);
    const auto baseline = pango_layout_get_baseline(layout) / double(PANGO_SCALE);
    y += (height - logical.height / double(PANGO_SCALE)) / 2 - logical.y / double(PANGO_SCALE) + baseline;
    cairo_user_to_device(paint, &x, &y);
    x = std::round(x);
    y = std::round(y);
    cairo_device_to_user(paint, &x, &y);
    cairo_move_to(paint, x, y - baseline);
    pango_cairo_show_layout(paint, layout);
}

} // namespace

struct WaylandMenu::State {
    struct PointerTarget {
        enum class Kind { action, back, run, decrease, value, increase };

        Kind kind;
        std::size_t index = 0;

        bool operator==(const PointerTarget&) const = default;
    };

    struct Output {
        State& owner;
        std::uint32_t name;
        wl_output* handle = nullptr;
        wl_surface* surface = nullptr;
        zwlr_layer_surface_v1* layer = nullptr;
        wp_viewport* viewport = nullptr;
        int width = 0;
        int height = 0;
        int scale = 1;

        Output(State& state, std::uint32_t id) : owner(state), name(id) {}
        ~Output();
    };

    struct Popup {
        State& owner;
        Output& output;
        Popup* parent = nullptr;
        std::vector<MenuPage> pages;
        std::uint64_t nextPage = 1;
        guint statusTimer = 0;
        wl_surface* surface = nullptr;
        xdg_surface* shellSurface = nullptr;
        xdg_popup* popup = nullptr;
        wp_viewport* viewport = nullptr;
        wp_fractional_scale_v1* fractional = nullptr;
        std::optional<std::size_t> hovered;
        PointerTarget::Kind hoveredControl = PointerTarget::Kind::action;
        std::optional<PointerTarget> pressedTarget;
        bool editingCountry = false;
        std::string countryCode;
        // The edited row is an index into the page's actions, which stays valid when rows are filtered.
        std::optional<std::size_t> editedAction;
        std::string valueInput;
        int width = 0;
        int height = 0;
        int requestedHeight = 0;
        int anchorX = 0;
        int anchorY = 0;
        bool opensLeft = false;
        bool configured = false;
        std::uint32_t scale = 0;

        Popup(State& state, Output& monitor, const std::vector<MenuItem>& entries, bool withKeyboard, std::size_t category = 0)
            : owner(state), output(monitor) {
            pages.emplace_back(nextPage++, withKeyboard);
            page().filter = category;
            page().load(entries);
        }
        ~Popup();
        MenuPage& page() { return pages.back(); }
        const MenuPage& page() const { return pages.back(); }
        bool hasBackHeader() const;
        int listTop() const;
        int contentHeight() const;
        std::size_t visibleRows() const;
    };

    struct Source {
        GSource source;
        State* owner;
        gpointer fd;
        bool reading;
    };

    struct PopupQuery {
        std::weak_ptr<Popup> popup;
        std::uint64_t pageId = 0;
        std::optional<std::size_t> provider;
        GSubprocess* process = nullptr;
        GCancellable* cancellation = nullptr;
        guint timeout = 0;

        ~PopupQuery() {
            if (timeout) g_source_remove(timeout);
            g_clear_object(&process);
            g_clear_object(&cancellation);
        }
    };

    // The status that a command started from a menu row may change.
    struct CommandTarget {
        std::weak_ptr<Popup> popup;
        std::uint64_t pageId;
        std::size_t provider;
        std::shared_ptr<Adjustment> adjustment = {};
    };

    wl_display* display;
    std::vector<MenuItem> items;
    std::filesystem::path palettePath;
    Palette palette;
    std::optional<std::filesystem::file_time_type> paletteModified;
    GApplication* app = nullptr;
    GSource* source = nullptr;
    guint repeatTimer = 0;
    std::optional<std::uint32_t> repeatingKey;
    xkb_keysym_t repeatSymbol = XKB_KEY_NoSymbol;
    int repeatRate = 0;
    int repeatDelay = 0;
    wl_registry* registry = nullptr;
    wl_compositor* compositor = nullptr;
    wl_shm* shm = nullptr;
    wl_seat* seat = nullptr;
    wl_pointer* pointer = nullptr;
    wl_keyboard* keyboard = nullptr;
    xdg_wm_base* shell = nullptr;
    zwlr_layer_shell_v1* layerShell = nullptr;
    wp_viewporter* viewporter = nullptr;
    wp_fractional_scale_manager_v1* fractionalManager = nullptr;
    wp_cursor_shape_manager_v1* cursorManager = nullptr;
    wp_cursor_shape_device_v1* cursor = nullptr;
    xkb_context* keyContext = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    xkb_state* keys = nullptr;
    PangoFontDescription* font = pango_font_description_new();
    wl_surface* pointerSurface = nullptr;
    double pointerX = 0;
    double pointerY = 0;
    double wheel = 0;
    std::list<std::unique_ptr<Pixels>> buffers;
    std::unique_ptr<Pixels> transparent;
    std::vector<std::unique_ptr<Output>> outputs;
    std::unique_ptr<Output> keyboardOutput;
    std::shared_ptr<Popup> activePopup;
    std::shared_ptr<Popup> mainPopup;
    bool prepared = false;
    bool broken = false;

    State(wl_display* connection, std::vector<MenuItem> entries, std::filesystem::path path)
        : display(connection), items(std::move(entries)), palettePath(std::move(path)) {
        pango_font_description_set_family(font, "Rubik, Sans");
        pango_font_description_set_weight(font, PANGO_WEIGHT_NORMAL);
        pango_font_description_set_absolute_size(font, fontSize * PANGO_SCALE);
    }
    ~State();

    bool prepare(bool waitForOutputs);
    bool start(GApplication* application);
    void disconnect();
    void refreshPalette();
    void createRoot(Output& output);
    void rootConfigured(Output& output, std::uint32_t serial, int width, int height);
    void render(Popup& popup);
    void useBuffer(wl_surface* surface, std::unique_ptr<Pixels> pixels);
    xdg_positioner* positioner(const Popup& popup, int height);
    void fitPopup(Popup& popup);
    void openRoot(Output& output, std::uint32_t serial);
    void openKeyboard();
    void closePopup();
    void closeSidePopup();
    void setRootInteractive(Output& output, bool active);
    void showPopup(const std::shared_ptr<Popup>& popup, std::uint32_t serial);
    void queryPopup(const std::shared_ptr<Popup>& popup, const std::vector<std::string>& arguments,
                    std::optional<std::size_t> provider = std::nullopt);
    void refreshStatus();
    void updateStatus(Popup& popup, MenuPage& page, std::size_t providerIndex, MenuStatus values);
    void showCategory(Popup& popup, std::size_t category, bool withKeyboard);
    void revealSelection(Popup& popup);
    void goBack(Popup& popup);
    Popup* popupUnderPointer() const;
    std::optional<std::size_t> itemUnderPointer(const Popup& popup) const;
    PointerTarget::Kind controlUnderPointer(const Popup& popup) const;
    std::optional<PointerTarget> targetUnderPointer(const Popup& popup) const;
    void hover();
    void scroll(Popup& popup, int direction);
    void button(std::uint32_t serial, std::uint32_t button, bool pressed);
    void select(Popup& popup, std::size_t index, bool withKeyboard);
    void launch(std::vector<std::string> arguments, std::unique_ptr<CommandTarget> target, bool keepOpen);
    std::unique_ptr<CommandTarget> commandTarget(const Popup& popup, const ActionRow& row) const;
    static void refreshTarget(const CommandTarget& target);
    void adjust(Popup& popup, std::size_t index, int direction);
    void reapplyValue(const Popup& popup, const ActionRow& row);
    void editValue(Popup& popup, std::size_t index);
    void stopEditingValue(Popup& popup);
    void submitValue(Popup& popup);
    bool editValueKey(Popup& popup, xkb_keysym_t symbol);
    static void runAdjustment(std::unique_ptr<CommandTarget> target);
    void submitCountry(Popup& popup);
    void editCountryCode(Popup& popup, xkb_keysym_t symbol);
    void navigate(Popup& popup, int direction, bool boundary = false);
    bool adjustmentSelected(const Popup& popup) const;
    void key(xkb_keysym_t symbol);
    bool canRepeatKey() const;
    void startKeyRepeat(std::uint32_t keycode, xkb_keysym_t symbol);
    void stopKeyRepeat();
    void updateSeat(std::uint32_t capabilities);
    void bind(wl_registry* registry, std::uint32_t name, std::string_view interface, std::uint32_t version);
    void removeOutput(std::uint32_t name);
    static gboolean prepare(GSource* source, gint* timeout);
    static gboolean check(GSource* source);
    static gboolean dispatch(GSource* source, GSourceFunc, gpointer);
};

WaylandMenu::State::Output::~Output() {
    if (viewport) wp_viewport_destroy(viewport);
    if (layer) zwlr_layer_surface_v1_destroy(layer);
    if (surface) wl_surface_destroy(surface);
    if (handle) {
        if (wl_output_get_version(handle) >= WL_OUTPUT_RELEASE_SINCE_VERSION) wl_output_release(handle);
        else wl_output_destroy(handle);
    }
}

WaylandMenu::State::Popup::~Popup() {
    if (statusTimer) g_source_remove(statusTimer);
    if (fractional) wp_fractional_scale_v1_destroy(fractional);
    if (viewport) wp_viewport_destroy(viewport);
    if (popup) xdg_popup_destroy(popup);
    if (shellSurface) xdg_surface_destroy(shellSurface);
    if (surface) wl_surface_destroy(surface);
}

bool WaylandMenu::State::Popup::hasBackHeader() const {
    return editingCountry || !page().title.empty();
}

int WaylandMenu::State::Popup::listTop() const {
    if (editingCountry) return countryInputTop + countryInputHeight + padding;
    return padding + (hasBackHeader() ? headingHeight : 0);
}

int WaylandMenu::State::Popup::contentHeight() const {
    const auto rows = editingCountry ? 1 : std::clamp(static_cast<int>(page().results.size()), 1, maxRows);
    return std::min(listTop() + rows * rowHeight + padding, output.height);
}

std::size_t WaylandMenu::State::Popup::visibleRows() const {
    if (editingCountry) return 0;
    return std::min(page().results.size(),
                    static_cast<std::size_t>(std::max(0, (height - listTop() - padding) / rowHeight)));
}

WaylandMenu::State::~State() {
    stopKeyRepeat();
    if (source) {
        auto* eventSource = reinterpret_cast<Source*>(source);
        if (eventSource->reading) wl_display_cancel_read(display);
        g_source_destroy(source);
        g_source_unref(source);
    }
    activePopup.reset();
    mainPopup.reset();
    keyboardOutput.reset();
    outputs.clear();
    buffers.clear();
    transparent.reset();
    pango_font_description_free(font);
    updateSeat(0);
    if (keyContext) xkb_context_unref(keyContext);
    if (seat) {
        if (wl_seat_get_version(seat) >= WL_SEAT_RELEASE_SINCE_VERSION) wl_seat_release(seat);
        else wl_seat_destroy(seat);
    }
    if (fractionalManager) wp_fractional_scale_manager_v1_destroy(fractionalManager);
    if (cursorManager) wp_cursor_shape_manager_v1_destroy(cursorManager);
    if (viewporter) wp_viewporter_destroy(viewporter);
    if (layerShell) {
        if (zwlr_layer_shell_v1_get_version(layerShell) >= ZWLR_LAYER_SHELL_V1_DESTROY_SINCE_VERSION) {
            zwlr_layer_shell_v1_destroy(layerShell);
        } else {
            wl_proxy_destroy(reinterpret_cast<wl_proxy*>(layerShell));
        }
    }
    if (shell) xdg_wm_base_destroy(shell);
    if (shm) wl_shm_destroy(shm);
    if (compositor) wl_compositor_destroy(compositor);
    if (registry) wl_registry_destroy(registry);
}

bool WaylandMenu::State::prepare(bool waitForOutputs) {
    if (prepared) return !broken;
    registry = wl_display_get_registry(display);
    static const wl_registry_listener listener{
        .global = [](void* data, wl_registry* registry, std::uint32_t name, const char* interface, std::uint32_t version) {
            static_cast<State*>(data)->bind(registry, name, interface, version);
        },
        .global_remove = [](void* data, wl_registry*, std::uint32_t name) {
            static_cast<State*>(data)->removeOutput(name);
        },
    };
    wl_registry_add_listener(registry, &listener, this);
    if (wl_display_roundtrip(display) < 0 || !compositor || !shm || !shell || !layerShell || !seat) {
        std::cerr << "Context menu requires Wayland with layer-shell, xdg-shell, and a seat\n";
        return false;
    }
    if (viewporter) {
        transparent = Pixels::create(shm, 1, 1);
        if (!transparent) {
            std::cerr << "Cannot allocate the desktop surface buffer\n";
            return false;
        }
    }
    prepared = true;
    for (auto& output : outputs) createRoot(*output);
    // Validate the protocol and buffers before replacing a running instance.
    // These desktop surfaces only begin receiving input in start().
    broken = wl_display_roundtrip(display) < 0 || broken;
    // A compositor may configure the layer surfaces after the sync reply.
    // The restart caller bounds the wait while the current instance still owns the menu.
    while (waitForOutputs && !broken && std::ranges::any_of(outputs, [](const auto& output) {
        return output->width == 0;
    })) {
        if (wl_display_dispatch(display) < 0) broken = true;
    }
    if (broken) {
        std::cerr << "Cannot prepare context menu desktop surfaces\n";
        return false;
    }
    // Load the font before the first right-click.
    auto* textContext = pango_font_map_create_context(pango_cairo_font_map_get_default());
    if (auto* loadedFont = pango_context_load_font(textContext, font)) g_object_unref(loadedFont);
    g_object_unref(textContext);
    return true;
}

bool WaylandMenu::State::start(GApplication* application) {
    if (!prepare(false)) return false;
    app = application;
    for (auto& output : outputs) {
        wl_surface_set_input_region(output->surface, nullptr);
        wl_surface_commit(output->surface);
    }
    if (wl_display_flush(display) < 0 && errno != EAGAIN) {
        std::cerr << "Cannot activate context menu desktop surfaces\n";
        return false;
    }

    static GSourceFuncs functions{
        .prepare = prepare, .check = check, .dispatch = dispatch, .finalize = nullptr,
        .closure_callback = nullptr, .closure_marshal = nullptr,
    };
    source = g_source_new(&functions, sizeof(Source));
    auto* eventSource = reinterpret_cast<Source*>(source);
    eventSource->owner = this;
    eventSource->fd = g_source_add_unix_fd(source, wl_display_get_fd(display), G_IO_IN);
    g_source_attach(source, nullptr);
    return true;
}

void WaylandMenu::State::disconnect() {
    if (broken) return;
    broken = true;
    std::cerr << "Wayland connection closed\n";
    g_application_quit(app);
}

gboolean WaylandMenu::State::prepare(GSource* source, gint* timeout) {
    auto& event = *reinterpret_cast<Source*>(source);
    auto& self = *event.owner;
    *timeout = -1;
    // GLib can call prepare again before checking an earlier poll.
    if (event.reading) wl_display_cancel_read(self.display);
    event.reading = wl_display_prepare_read(self.display) == 0;
    const int flushed = wl_display_flush(self.display);
    if (flushed < 0 && errno != EAGAIN) {
        if (event.reading) wl_display_cancel_read(self.display);
        event.reading = false;
        self.disconnect();
        return true;
    }
    g_source_modify_unix_fd(source, event.fd, static_cast<GIOCondition>(G_IO_IN | (flushed < 0 ? G_IO_OUT : 0)));
    return !event.reading;
}

gboolean WaylandMenu::State::check(GSource* source) {
    auto& event = *reinterpret_cast<Source*>(source);
    auto& self = *event.owner;
    const auto ready = g_source_query_unix_fd(source, event.fd);
    if (event.reading) {
        event.reading = false;
        if (ready & G_IO_IN) {
            if (wl_display_read_events(self.display) < 0) self.disconnect();
        } else {
            wl_display_cancel_read(self.display);
        }
    }
    if (ready & (G_IO_ERR | G_IO_HUP | G_IO_NVAL)) self.disconnect();
    return ready != 0;
}

gboolean WaylandMenu::State::dispatch(GSource* source, GSourceFunc, gpointer) {
    auto& self = *reinterpret_cast<Source*>(source)->owner;
    if (!self.broken && wl_display_dispatch_pending(self.display) < 0) self.disconnect();
    return !self.broken;
}

void WaylandMenu::State::bind(wl_registry* reg, std::uint32_t name, std::string_view iface, std::uint32_t version) {
    if (iface == wl_compositor_interface.name) {
        compositor = static_cast<wl_compositor*>(wl_registry_bind(reg, name, &wl_compositor_interface, std::min(version, 4u)));
    } else if (iface == wl_shm_interface.name) {
        shm = static_cast<wl_shm*>(wl_registry_bind(reg, name, &wl_shm_interface, 1));
    } else if (iface == xdg_wm_base_interface.name) {
        shell = static_cast<xdg_wm_base*>(wl_registry_bind(reg, name, &xdg_wm_base_interface, std::min(version, 3u)));
        static const xdg_wm_base_listener ping{
            .ping = [](void*, xdg_wm_base* base, std::uint32_t serial) { xdg_wm_base_pong(base, serial); },
        };
        xdg_wm_base_add_listener(shell, &ping, nullptr);
    } else if (iface == zwlr_layer_shell_v1_interface.name) {
        layerShell = static_cast<zwlr_layer_shell_v1*>(wl_registry_bind(
            reg, name, &zwlr_layer_shell_v1_interface, std::min(version, 4u)));
    } else if (iface == wp_viewporter_interface.name) {
        viewporter = static_cast<wp_viewporter*>(wl_registry_bind(reg, name, &wp_viewporter_interface, 1));
    } else if (iface == wp_fractional_scale_manager_v1_interface.name) {
        fractionalManager = static_cast<wp_fractional_scale_manager_v1*>(wl_registry_bind(
            reg, name, &wp_fractional_scale_manager_v1_interface, 1));
    } else if (iface == wp_cursor_shape_manager_v1_interface.name) {
        cursorManager = static_cast<wp_cursor_shape_manager_v1*>(wl_registry_bind(
            reg, name, &wp_cursor_shape_manager_v1_interface, 1));
        if (pointer) cursor = wp_cursor_shape_manager_v1_get_pointer(cursorManager, pointer);
    } else if (iface == wl_seat_interface.name && !seat) {
        seat = static_cast<wl_seat*>(wl_registry_bind(reg, name, &wl_seat_interface, std::min(version, 7u)));
        static const wl_seat_listener listener{
            .capabilities = [](void* data, wl_seat*, std::uint32_t caps) { static_cast<State*>(data)->updateSeat(caps); },
            .name = [](void*, wl_seat*, const char*) {},
        };
        wl_seat_add_listener(seat, &listener, this);
    } else if (iface == wl_output_interface.name) {
        auto output = std::make_unique<Output>(*this, name);
        output->handle = static_cast<wl_output*>(wl_registry_bind(reg, name, &wl_output_interface, std::min(version, 3u)));
        static const wl_output_listener listener{
            .geometry = [](void*, wl_output*, int, int, int, int, int, const char*, const char*, int) {},
            .mode = [](void*, wl_output*, std::uint32_t, int, int, int) {},
            .done = [](void*, wl_output*) {},
            .scale = [](void* data, wl_output*, int scale) {
                auto& output = *static_cast<Output*>(data);
                output.scale = std::max(1, scale);
                const auto& owner = output.owner;
                for (const auto& popup : {owner.activePopup, owner.mainPopup}) {
                    if (popup && &popup->output == &output && popup->scale == 0) output.owner.render(*popup);
                }
            },
            .name = nullptr,
            .description = nullptr,
        };
        wl_output_add_listener(output->handle, &listener, output.get());
        if (prepared) createRoot(*output);
        outputs.push_back(std::move(output));
    }
}

void WaylandMenu::State::removeOutput(std::uint32_t name) {
    const auto removed = std::ranges::find_if(outputs, [name](const auto& output) { return output->name == name; });
    if (removed == outputs.end()) return;
    if (activePopup && &activePopup->output == removed->get()) closePopup();
    if (pointerSurface == (*removed)->surface) pointerSurface = nullptr;
    outputs.erase(removed);
}

void WaylandMenu::State::createRoot(Output& output) {
    const bool keyboardPopup = &output == keyboardOutput.get();
    output.surface = wl_compositor_create_surface(compositor);
    output.layer = zwlr_layer_shell_v1_get_layer_surface(
        layerShell, output.surface, output.handle,
        keyboardPopup ? ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY : ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM, "context-menu");
    if (transparent) output.viewport = wp_viewporter_get_viewport(viewporter, output.surface);

    static const zwlr_layer_surface_v1_listener listener{
        .configure = [](void* data, zwlr_layer_surface_v1*, std::uint32_t serial, std::uint32_t width, std::uint32_t height) {
            auto& output = *static_cast<Output*>(data);
            output.owner.rootConfigured(output, serial, static_cast<int>(width), static_cast<int>(height));
        },
        .closed = [](void* data, zwlr_layer_surface_v1*) {
            auto& output = *static_cast<Output*>(data);
            auto& self = output.owner;
            if (&output == self.keyboardOutput.get()) {
                if (self.activePopup) self.closePopup();
                else self.keyboardOutput.reset();
            } else {
                self.removeOutput(output.name);
            }
        },
    };
    zwlr_layer_surface_v1_add_listener(output.layer, &listener, &output);
    zwlr_layer_surface_v1_set_anchor(output.layer, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM
        | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_size(output.layer, 0, 0);
    zwlr_layer_surface_v1_set_exclusive_zone(output.layer, -1);
    if (keyboardPopup) {
        zwlr_layer_surface_v1_set_keyboard_interactivity(output.layer, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
    }
    if (!source) {
        auto* emptyRegion = wl_compositor_create_region(compositor);
        wl_surface_set_input_region(output.surface, emptyRegion);
        wl_region_destroy(emptyRegion);
    }
    wl_surface_commit(output.surface);
}

void WaylandMenu::State::rootConfigured(Output& output, std::uint32_t serial, int width, int height) {
    zwlr_layer_surface_v1_ack_configure(output.layer, serial);
    if (width <= 0 || height <= 0) return;
    // Changing the layer can produce another configure without changing the geometry.
    if (width == output.width && height == output.height) {
        wl_surface_commit(output.surface);
        return;
    }
    const bool keyboardPopup = &output == keyboardOutput.get();
    if (activePopup && &activePopup->output == &output) {
        closePopup();
        if (keyboardPopup) return;
    }
    output.width = width;
    output.height = height;
    if (output.viewport) {
        wp_viewport_set_destination(output.viewport, width, height);
        wl_surface_attach(output.surface, transparent->buffer, 0, 0);
        wl_surface_damage(output.surface, 0, 0, width, height);
        wl_surface_commit(output.surface);
    } else if (auto pixels = Pixels::create(shm, width, height)) {
        wl_surface_damage(output.surface, 0, 0, width, height);
        useBuffer(output.surface, std::move(pixels));
    } else {
        std::cerr << "Cannot allocate the desktop surface buffer\n";
        if (!source) broken = true;
        if (keyboardPopup) keyboardOutput.reset();
        return;
    }
    if (keyboardPopup) {
        auto popup = std::make_shared<Popup>(*this, output, items, true);
        showPopup(popup, 0);
    }
}

void WaylandMenu::State::useBuffer(wl_surface* surface, std::unique_ptr<Pixels> pixels) {
    static const wl_buffer_listener listener{
        .release = [](void* data, wl_buffer* released) {
            auto& buffers = static_cast<State*>(data)->buffers;
            buffers.remove_if([released](const auto& pixels) { return pixels->buffer == released; });
        },
    };
    wl_buffer_add_listener(pixels->buffer, &listener, this);
    wl_surface_attach(surface, pixels->buffer, 0, 0);
    buffers.push_back(std::move(pixels));
    wl_surface_commit(surface);
}

void WaylandMenu::State::refreshPalette() {
    std::error_code error;
    const auto modified = std::filesystem::last_write_time(palettePath, error);
    if (error || modified == paletteModified) return;
    paletteModified = modified;
    if (auto result = readPalette(palettePath)) {
        palette = *result;
    } else {
        std::cerr << "Cannot load context menu colors: " << result.error() << '\n';
    }
}

void WaylandMenu::State::render(Popup& popup) {
    if (!popup.configured || popup.width <= 0 || popup.height <= 0) return;
    const double scale = popup.scale ? popup.scale / double(scaleUnits) : popup.output.scale;
    const int width = static_cast<int>(std::ceil(popup.width * scale));
    const int height = static_cast<int>(std::ceil(popup.height * scale));
    auto pixels = Pixels::create(shm, width, height);
    if (!pixels) {
        std::cerr << "Cannot allocate the context menu buffer\n";
        return;
    }
    auto* canvas = cairo_image_surface_create_for_data(static_cast<unsigned char*>(pixels->data), CAIRO_FORMAT_ARGB32,
                                                       width, height, pixels->stride);
    auto* paint = cairo_create(canvas);
    cairo_scale(paint, width / double(popup.width), height / double(popup.height));
    roundedRectangle(paint, 0.5, 0.5, popup.width - 1, popup.height - 1, surfaceRadius - 0.5);
    color(paint, palette.background);
    cairo_fill_preserve(paint);
    color(paint, palette.foreground, 0.18);
    cairo_set_line_width(paint, 1);
    cairo_stroke(paint);

    auto* layout = pango_cairo_create_layout(paint);
    pango_layout_set_font_description(layout, font);
    pango_layout_set_single_paragraph_mode(layout, true);
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);

    const auto& page = popup.page();
    const int listTop = popup.listTop();
    const bool editing = popup.editingCountry;
    if (popup.hasBackHeader()) {
        const auto& heading = editing ? page.actions[page.results[*page.selected]].item.label : page.title;
        color(paint, palette.accent);
        drawText(paint, layout, "‹  " + heading, inset, padding, popup.width - 2 * inset, headingHeight);
    }

    if (editing) {
        const auto& input = popup.countryCode;
        const int runX = popup.width - padding - countryRunWidth;
        color(paint, palette.highlight);
        roundedRectangle(paint, padding, countryInputTop, runX - 2 * padding, countryInputHeight, controlRadius);
        cairo_fill(paint);
        color(paint, palette.foreground, input.empty() ? 0.72 : 1);
        drawText(paint, layout, input.empty() ? "Country code · e.g. DE" : input,
                 inset, countryInputTop, runX - 2 * inset, countryInputHeight);
        if (!input.empty() && !pango_layout_is_ellipsized(layout)) {
            PangoRectangle caret;
            pango_layout_get_cursor_pos(layout, static_cast<int>(input.size()), &caret, nullptr);
            const double x = std::floor(inset + caret.x / double(PANGO_SCALE)) + 0.5;
            cairo_move_to(paint, x, countryInputTop + 10);
            cairo_line_to(paint, x, countryInputTop + countryInputHeight - 10);
            cairo_stroke(paint);
        }

        const bool ready = input.size() == 2;
        color(paint, palette.selectionBackground, ready ? 1 : 0.5);
        roundedRectangle(paint, runX, countryInputTop, countryRunWidth, countryInputHeight, controlRadius);
        cairo_fill(paint);
        color(paint, ready ? palette.selectionForeground : palette.foreground, ready ? 1 : 0.55);
        drawText(paint, layout, "Run", runX, countryInputTop, countryRunWidth, countryInputHeight, PANGO_ALIGN_CENTER);
    }

    if (!editing && page.results.empty()) {
        color(paint, palette.foreground, 0.72);
        drawText(paint, layout, page.message, inset, listTop, popup.width - 2 * inset, rowHeight);
    }
    if (!editing) {
        for (std::size_t row = 0; row < popup.visibleRows(); ++row) {
            const auto index = row + page.first;
            const auto& action = page.actions[page.results[index]];
            const auto& item = action.item;
            const int y = listTop + static_cast<int>(row) * rowHeight;
            if (action.sectionHeading) {
                color(paint, palette.accent, 0.10);
                roundedRectangle(paint, padding, y + 4, popup.width - 2 * padding, rowHeight - 9, controlRadius);
                cairo_fill(paint);
                color(paint, palette.accent);
                auto* style = pango_attr_list_new();
                pango_attr_list_insert(style, pango_attr_weight_new(PANGO_WEIGHT_SEMIBOLD));
                pango_layout_set_attributes(layout, style);
                pango_attr_list_unref(style);
                drawText(paint, layout, item.label, inset + 3, y, popup.width - 2 * inset - 3, rowHeight - 1);
                pango_layout_set_attributes(layout, nullptr);
                continue;
            }
            const bool selected = page.selected == index;
            if (popup.hovered == index || selected) {
                color(paint, selected ? palette.selectionBackground : palette.highlight);
                roundedRectangle(paint, padding, y, popup.width - 2 * padding, rowHeight - 2, controlRadius);
                cairo_fill(paint);
            }
            std::string detail;
            int detailWidth = 0;
            if (action.provider && !item.statusKey.empty()) {
                const auto& provider = page.providers[*action.provider];
                detailWidth = std::min(150, popup.width / 3);
                detail = "Checking…";
                if (provider.values) {
                    const auto value = provider.values->find(item.statusKey);
                    detail = value == provider.values->end() ? "Unavailable" : value->second;
                }
            } else if (item.kind == MenuItem::Kind::submenu || item.kind == MenuItem::Kind::source) {
                detail = "›";
                detailWidth = inset;
            }
            const int labelWidth = popup.width - 2 * inset - detailWidth - (detailWidth ? padding : 0);
            const auto textColor = selected ? palette.selectionForeground : palette.foreground;
            if (item.kind == MenuItem::Kind::adjust) {
                const int controls = popup.width - padding - stepControlWidth;
                color(paint, textColor);
                drawText(paint, layout, item.label, inset, y, controls - inset - padding, rowHeight - 2);
                const bool editingValue = popup.editedAction == page.results[index];
                const int valueX = controls + stepButtonWidth;
                using Control = PointerTarget::Kind;
                if (editingValue || (popup.hovered == index && popup.hoveredControl == Control::value)) {
                    color(paint, textColor, 0.10);
                    roundedRectangle(paint, valueX + 3, y + 4, stepValueWidth - 6, rowHeight - 10, detailRadius);
                    cairo_fill_preserve(paint);
                    color(paint, editingValue && !selected ? palette.accent : textColor, editingValue ? 1 : 0);
                    cairo_stroke(paint);
                }
                const bool typed = editingValue && !popup.valueInput.empty();
                color(paint, textColor, typed ? 1 : editingValue ? 0.45 : selected ? 1 : 0.72);
                drawText(paint, layout, typed ? popup.valueInput : detail, valueX, y, stepValueWidth, rowHeight - 2, PANGO_ALIGN_CENTER);
                if (typed) {
                    PangoRectangle caret;
                    pango_layout_get_cursor_pos(layout, static_cast<int>(popup.valueInput.size()), &caret, nullptr);
                    const double x = std::floor(valueX + caret.x / double(PANGO_SCALE)) + 1.5;
                    cairo_move_to(paint, x, y + 9);
                    cairo_line_to(paint, x, y + rowHeight - 11);
                    cairo_stroke(paint);
                }
                for (const int direction : {-1, 1}) {
                    const int x = direction < 0 ? controls : valueX + stepValueWidth;
                    const bool hovered = popup.hovered == index
                        && popup.hoveredControl == (direction < 0 ? Control::decrease : Control::increase);
                    color(paint, textColor, hovered ? 0.26 : 0.10);
                    roundedRectangle(paint, x + 3, y + 4, stepButtonWidth - 6, rowHeight - 10, detailRadius);
                    cairo_fill(paint);
                    color(paint, textColor);
                    drawText(paint, layout, direction < 0 ? "−" : "+", x, y, stepButtonWidth, rowHeight - 2, PANGO_ALIGN_CENTER);
                }
                continue;
            }
            color(paint, textColor, item.kind == MenuItem::Kind::disabled ? 0.72 : 1);
            if (item.kind == MenuItem::Kind::disabled && item.label.empty() && !item.statusKey.empty()) {
                drawText(paint, layout, detail, inset, y, popup.width - 2 * inset, rowHeight - 2);
                continue;
            }
            drawText(paint, layout, item.label, inset, y, labelWidth, rowHeight - 2);
            if (detailWidth) {
                color(paint, textColor, selected ? 1 : 0.72);
                drawText(paint, layout, detail, popup.width - inset - detailWidth, y, detailWidth,
                         rowHeight - 2, PANGO_ALIGN_RIGHT);
            }
        }
    } else {
        color(paint, palette.foreground, 0.72);
        drawText(paint, layout, "Enter a two-letter country code.", inset, listTop,
                 popup.width - 2 * inset, rowHeight);
    }

    if (!editing && popup.visibleRows() > 0 && popup.visibleRows() < page.results.size()) {
        const int trackHeight = popup.visibleRows() * rowHeight;
        const double unit = trackHeight / static_cast<double>(page.results.size());
        color(paint, palette.foreground, 0.4);
        roundedRectangle(paint, popup.width - 5, listTop + page.first * unit, 2, popup.visibleRows() * unit, 1);
        cairo_fill(paint);
    }
    g_object_unref(layout);
    cairo_destroy(paint);
    cairo_surface_destroy(canvas);

    if (popup.viewport) {
        wp_viewport_set_destination(popup.viewport, popup.width, popup.height);
    } else if (wl_surface_get_version(popup.surface) >= WL_SURFACE_SET_BUFFER_SCALE_SINCE_VERSION) {
        wl_surface_set_buffer_scale(popup.surface, popup.output.scale);
    }
    wl_surface_damage(popup.surface, 0, 0, popup.width, popup.height);
    useBuffer(popup.surface, std::move(pixels));
}

xdg_positioner* WaylandMenu::State::positioner(const Popup& popup, int height) {
    auto* position = xdg_wm_base_create_positioner(shell);
    xdg_positioner_set_size(position, popup.width, height);
    if (popup.parent) {
        xdg_positioner_set_anchor_rect(position, 0, popup.anchorY, popup.parent->width, rowHeight);
        xdg_positioner_set_anchor(position, popup.opensLeft ? XDG_POSITIONER_ANCHOR_TOP_LEFT : XDG_POSITIONER_ANCHOR_TOP_RIGHT);
        xdg_positioner_set_gravity(position, popup.opensLeft ? XDG_POSITIONER_GRAVITY_BOTTOM_LEFT : XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
        xdg_positioner_set_constraint_adjustment(position, XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_X
            | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y);
        return position;
    }
    const bool centered = &popup.output == keyboardOutput.get();
    const int x = centered ? (popup.output.width - popup.width) / 2 : popup.anchorX;
    const int y = centered ? (popup.output.height - height) / 2 : popup.anchorY;
    xdg_positioner_set_anchor_rect(position, x, y, 1, 1);
    xdg_positioner_set_anchor(position, centered ? XDG_POSITIONER_ANCHOR_TOP_LEFT : XDG_POSITIONER_ANCHOR_BOTTOM_RIGHT);
    xdg_positioner_set_gravity(position, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
    xdg_positioner_set_constraint_adjustment(position, XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_X
        | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X
        | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y);
    return position;
}

void WaylandMenu::State::setRootInteractive(Output& output, bool active) {
    if (zwlr_layer_surface_v1_get_version(output.layer) >= ZWLR_LAYER_SURFACE_V1_SET_LAYER_SINCE_VERSION) {
        zwlr_layer_surface_v1_set_layer(output.layer, active ? ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY : ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM);
    }
    zwlr_layer_surface_v1_set_keyboard_interactivity(
        output.layer, active ? (zwlr_layer_surface_v1_get_version(output.layer) >= 4
            ? ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND : ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE)
            : ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    // The popup grabs outside clicks. The promoted desktop surface must not
    // block input to the windows it is temporarily stacked above.
    auto* region = active ? wl_compositor_create_region(compositor) : nullptr;
    wl_surface_set_input_region(output.surface, region);
    if (region) wl_region_destroy(region);
    wl_surface_commit(output.surface);
}

void WaylandMenu::State::openRoot(Output& output, std::uint32_t serial) {
    if (output.width <= 0 || output.height <= 0) return;
    closePopup();
    refreshPalette();
    auto root = std::make_shared<Popup>(*this, output, items, false);
    root->anchorX = std::clamp(static_cast<int>(pointerX), 0, output.width - 1);
    root->anchorY = std::clamp(static_cast<int>(pointerY), 0, output.height - 1);
    showPopup(root, serial);
    setRootInteractive(output, true);
}

void WaylandMenu::State::openKeyboard() {
    if (keyboardOutput) return;
    closePopup();
    refreshPalette();
    // A null wl_output lets the compositor choose the active monitor.
    keyboardOutput = std::make_unique<Output>(*this, 0);
    createRoot(*keyboardOutput);
}

void WaylandMenu::State::showPopup(const std::shared_ptr<Popup>& popup, std::uint32_t serial) {
    popup->width = std::min(popup->parent ? sideMenuWidth : mainMenuWidth, popup->output.width);
    popup->requestedHeight = popup->height = xdg_wm_base_get_version(shell) >= XDG_POPUP_REPOSITION_SINCE_VERSION
        ? popup->contentHeight() : std::min(2 * padding + headingHeight + maxRows * rowHeight, popup->output.height);
    popup->surface = wl_compositor_create_surface(compositor);
    popup->shellSurface = xdg_wm_base_get_xdg_surface(shell, popup->surface);
    auto* geometry = positioner(*popup, popup->height);
    popup->popup = xdg_surface_get_popup(popup->shellSurface, popup->parent ? popup->parent->shellSurface : nullptr, geometry);
    xdg_positioner_destroy(geometry);
    if (!popup->parent) {
        zwlr_layer_surface_v1_get_popup(popup->output.layer, popup->popup);
        if (serial) xdg_popup_grab(popup->popup, seat, serial);
    }

    static const xdg_popup_listener popupListener{
        .configure = [](void* data, xdg_popup*, int x, int, int width, int height) {
            auto& popup = *static_cast<Popup*>(data);
            if (popup.parent && x != 0) popup.opensLeft = x < 0;
            popup.width = width;
            popup.height = height;
        },
        .popup_done = [](void* data, xdg_popup*) {
            auto& popup = *static_cast<Popup*>(data);
            if (popup.parent) popup.owner.closeSidePopup();
            else popup.owner.closePopup();
        },
        .repositioned = [](void*, xdg_popup*, std::uint32_t) {},
    };
    static const xdg_surface_listener surfaceListener{
        .configure = [](void* data, xdg_surface* surface, std::uint32_t serial) {
            auto& popup = *static_cast<Popup*>(data);
            xdg_surface_ack_configure(surface, serial);
            xdg_surface_set_window_geometry(surface, 0, 0, popup.width, popup.height);
            popup.configured = true;
            popup.owner.revealSelection(popup);
            popup.owner.render(popup);
            popup.owner.refreshStatus();
        },
    };
    xdg_popup_add_listener(popup->popup, &popupListener, popup.get());
    xdg_surface_add_listener(popup->shellSurface, &surfaceListener, popup.get());
    if (viewporter && fractionalManager) {
        popup->viewport = wp_viewporter_get_viewport(viewporter, popup->surface);
        popup->fractional = wp_fractional_scale_manager_v1_get_fractional_scale(fractionalManager, popup->surface);
        static const wp_fractional_scale_v1_listener scaleListener{
            .preferred_scale = [](void* data, wp_fractional_scale_v1*, std::uint32_t scale) {
                auto& popup = *static_cast<Popup*>(data);
                popup.scale = scale;
                popup.owner.render(popup);
            },
        };
        wp_fractional_scale_v1_add_listener(popup->fractional, &scaleListener, popup.get());
    }
    activePopup = popup;
    wl_surface_commit(popup->surface);
    if (!popup->parent) {
        popup->statusTimer = g_timeout_add(1000, [](gpointer data) -> gboolean {
            static_cast<State*>(data)->refreshStatus();
            return G_SOURCE_CONTINUE;
        }, this);
    }
}

void WaylandMenu::State::fitPopup(Popup& popup) {
    if (xdg_popup_get_version(popup.popup) < XDG_POPUP_REPOSITION_SINCE_VERSION) return;
    const auto desired = popup.contentHeight();
    if (desired == popup.requestedHeight) return;
    popup.requestedHeight = desired;
    auto* geometry = positioner(popup, desired);
    xdg_popup_reposition(popup.popup, geometry, 1);
    xdg_positioner_destroy(geometry);
    wl_surface_commit(popup.surface);
}

void WaylandMenu::State::closePopup() {
    stopKeyRepeat();
    if (!activePopup) return;
    auto& output = activePopup->output;
    if (popupUnderPointer()) pointerSurface = nullptr;
    activePopup.reset();
    mainPopup.reset();
    if (&output == keyboardOutput.get()) {
        if (pointerSurface == output.surface) pointerSurface = nullptr;
        keyboardOutput.reset();
    } else {
        setRootInteractive(output, false);
    }
}

void WaylandMenu::State::closeSidePopup() {
    if (!mainPopup) return;
    stopKeyRepeat();
    if (pointerSurface == activePopup->surface) pointerSurface = nullptr;
    activePopup = std::move(mainPopup);
    render(*activePopup);
}

void WaylandMenu::State::refreshStatus() {
    for (const auto& popup : {activePopup, mainPopup}) {
        if (!popup || !popup->configured || popup->editingCountry) continue;
        auto& page = popup->page();
        std::vector<bool> needed(page.providers.size());
        for (const auto index : page.conditionalRows) needed[*page.actions[index].provider] = true;
        for (std::size_t offset = 0; offset < popup->visibleRows(); ++offset) {
            const auto& row = page.actions[page.results[page.first + offset]];
            if (row.provider && !row.item.statusKey.empty()) needed[*row.provider] = true;
        }
        for (std::size_t index = 0; index < needed.size(); ++index) {
            auto& provider = page.providers[index];
            if (!needed[index] || provider.pending || g_get_monotonic_time() < provider.nextQuery) continue;
            // Stay below whole seconds so that a slightly early timer tick still counts.
            if (provider.interval) provider.nextQuery = g_get_monotonic_time() + provider.interval * G_USEC_PER_SEC - G_USEC_PER_SEC / 2;
            queryPopup(popup, provider.arguments, index);
        }
    }
}

void WaylandMenu::State::updateStatus(Popup& popup, MenuPage& page, std::size_t providerIndex, MenuStatus values) {
    auto& provider = page.providers[providerIndex];
    provider.pending = false;
    if (provider.values == values) return;
    std::optional<MenuStatus> snapshot(std::move(values));
    const bool visibilityChanged = std::ranges::any_of(page.conditionalRows, [&](auto index) {
        const auto& row = page.actions[index];
        return row.provider == providerIndex && row.visible(provider.values) != row.visible(snapshot);
    });
    provider.values = std::move(snapshot);
    if (visibilityChanged) {
        const auto first = page.first;
        const bool current = &page == &popup.page();
        const bool selectionVisible = current && page.selected && *page.selected >= first
            && *page.selected < first + popup.visibleRows();
        page.filterActions();
        if (current) {
            page.first = std::min(first, page.results.size() - popup.visibleRows());
            if (selectionVisible) revealSelection(popup);
            popup.hovered.reset();
            popup.pressedTarget.reset();
            fitPopup(popup);
        }
    }
    if (&page == &popup.page()) render(popup);
}

void WaylandMenu::State::queryPopup(const std::shared_ptr<Popup>& popup, const std::vector<std::string>& arguments,
                                   std::optional<std::size_t> provider) {
    auto load = std::make_unique<PopupQuery>();
    load->popup = popup;
    load->pageId = popup->page().id;
    load->provider = provider;
    const auto argv = commandArgs(arguments);
    GError* error = nullptr;
    load->process = g_subprocess_newv(argv.data(), G_SUBPROCESS_FLAGS_STDOUT_PIPE, &error);
    if (!load->process) {
        std::cerr << "Cannot query " << arguments.front() << ": " << error->message << '\n';
        g_error_free(error);
        if (provider) {
            updateStatus(*popup, popup->page(), *provider, {});
        } else {
            popup->page().message = "Menu items unavailable";
        }
        return;
    }
    if (provider) popup->page().providers[*provider].pending = true;
    load->cancellation = g_cancellable_new();
    // A network snapshot allows one second each for NetworkManager and systemd.
    load->timeout = g_timeout_add(provider ? 2500 : 750, [](gpointer data) -> gboolean {
        auto& load = *static_cast<PopupQuery*>(data);
        load.timeout = 0;
        g_subprocess_force_exit(load.process);
        g_cancellable_cancel(load.cancellation);
        return G_SOURCE_REMOVE;
    }, load.get());
    auto* pending = load.release();
    g_subprocess_communicate_utf8_async(pending->process, nullptr, pending->cancellation,
        [](GObject* object, GAsyncResult* result, gpointer data) {
            const std::unique_ptr<PopupQuery> load(static_cast<PopupQuery*>(data));
            gchar* output = nullptr;
            GError* error = nullptr;
            const bool read = g_subprocess_communicate_utf8_finish(G_SUBPROCESS(object), result, &output, nullptr, &error);
            if (auto popup = load->popup.lock()) {
                const auto page = std::ranges::find(popup->pages, load->pageId, &MenuPage::id);
                if (page != popup->pages.end()) {
                    const bool success = read && output && g_subprocess_get_successful(load->process);
                    if (load->provider) {
                        auto status = success ? readMenuStatus(output) : std::unexpected(std::string("Status command failed"));
                        popup->owner.updateStatus(*popup, *page, *load->provider, status ? std::move(*status) : MenuStatus{});
                        auto& provider = page->providers[*load->provider];
                        if (std::exchange(provider.outdated, false)) {
                            provider.nextQuery = 0;
                            popup->owner.refreshStatus();
                        }
                    } else {
                        auto entries = success ? readSubmenu(output)
                            : std::unexpected(error ? std::string(error->message) : "Menu source failed");
                        if (entries) {
                            page->load(*entries);
                        } else {
                            std::cerr << "Cannot load menu source: " << entries.error() << '\n';
                            page->message = "Menu items unavailable";
                        }
                        if (&*page == &popup->page()) {
                            popup->owner.fitPopup(*popup);
                            popup->owner.render(*popup);
                        }
                    }
                }
            }
            g_free(output);
            g_clear_error(&error);
        }, pending);
}

std::optional<std::size_t> WaylandMenu::State::itemUnderPointer(const Popup& popup) const {
    if (popup.editingCountry || pointerX < padding || pointerX >= popup.width - padding || pointerY < popup.listTop()) {
        return std::nullopt;
    }
    const auto row = static_cast<std::size_t>((pointerY - popup.listTop()) / rowHeight);
    if (row >= popup.visibleRows()) return std::nullopt;
    const auto& page = popup.page();
    const auto index = page.first + row;
    if (page.actions[page.results[index]].item.kind == MenuItem::Kind::disabled) return std::nullopt;
    return index;
}

WaylandMenu::State::PointerTarget::Kind WaylandMenu::State::controlUnderPointer(const Popup& popup) const {
    using Kind = PointerTarget::Kind;
    const auto index = itemUnderPointer(popup);
    if (!index) return Kind::action;
    const auto& page = popup.page();
    const double x = pointerX - (popup.width - padding - stepControlWidth);
    if (page.actions[page.results[*index]].item.kind != MenuItem::Kind::adjust || x < 0) return Kind::action;
    if (x < stepButtonWidth) return Kind::decrease;
    return x < stepButtonWidth + stepValueWidth ? Kind::value : Kind::increase;
}

std::optional<WaylandMenu::State::PointerTarget> WaylandMenu::State::targetUnderPointer(const Popup& popup) const {
    using Kind = PointerTarget::Kind;
    if (const auto item = itemUnderPointer(popup)) return PointerTarget{controlUnderPointer(popup), *item};
    if (pointerX < padding || pointerX >= popup.width - padding) return std::nullopt;
    if (popup.hasBackHeader() && pointerY >= padding && pointerY < padding + headingHeight) {
        return PointerTarget{Kind::back};
    }
    if (popup.editingCountry && pointerY >= countryInputTop && pointerY < countryInputTop + countryInputHeight
        && pointerX >= popup.width - padding - countryRunWidth) {
        return PointerTarget{Kind::run};
    }
    return std::nullopt;
}

WaylandMenu::State::Popup* WaylandMenu::State::popupUnderPointer() const {
    if (activePopup && pointerSurface == activePopup->surface) return activePopup.get();
    if (mainPopup && pointerSurface == mainPopup->surface) return mainPopup.get();
    return nullptr;
}

void WaylandMenu::State::hover() {
    auto* popup = popupUnderPointer();
    if (!popup) return;
    const auto item = itemUnderPointer(*popup);
    const auto control = controlUnderPointer(*popup);
    if (item == popup->hovered && control == popup->hoveredControl) return;
    popup->hovered = item;
    popup->hoveredControl = control;
    render(*popup);
}

void WaylandMenu::State::scroll(Popup& popup, int direction) {
    if (popup.editingCountry || !popup.visibleRows()) return;
    auto& page = popup.page();
    const auto limit = page.results.size() - popup.visibleRows();
    if (const auto item = itemUnderPointer(popup); item && !limit
        && page.actions[page.results[*item]].item.kind == MenuItem::Kind::adjust) {
        adjust(popup, *item, -direction);
        return;
    }
    const auto first = direction > 0 ? std::min(limit, page.first + 1) : (page.first > 0 ? page.first - 1 : 0);
    if (first == page.first) return;
    if (&popup == mainPopup.get()) closeSidePopup();
    page.first = first;
    popup.pressedTarget.reset();
    popup.hovered = itemUnderPointer(popup);
    popup.hoveredControl = controlUnderPointer(popup);
    render(popup);
    refreshStatus();
}

void WaylandMenu::State::showCategory(Popup& popup, std::size_t category, bool withKeyboard) {
    if (!popup.configured || (mainPopup && activePopup->pages.front().filter == category)) return;
    closeSidePopup();
    mainPopup = activePopup;
    popup.hovered.reset();
    render(popup);

    auto side = std::make_shared<Popup>(*this, popup.output, items, withKeyboard, category);
    side->parent = &popup;
    side->anchorY = popup.listTop() + static_cast<int>(*popup.page().selected - popup.page().first) * rowHeight;
    showPopup(side, 0);
}

void WaylandMenu::State::goBack(Popup& popup) {
    stopKeyRepeat();
    if (popup.editingCountry) {
        popup.editingCountry = false;
        popup.countryCode.clear();
    } else if (popup.pages.size() > 1) {
        popup.pages.pop_back();
    } else if (popup.parent) {
        closeSidePopup();
        return;
    } else {
        closePopup();
        return;
    }
    revealSelection(popup);
    popup.hovered.reset();
    fitPopup(popup);
    render(popup);
    refreshStatus();
}

void WaylandMenu::State::select(Popup& popup, std::size_t index, bool withKeyboard) {
    auto& page = popup.page();
    const auto& item = page.actions[page.results[index]].item;
    if (item.kind == MenuItem::Kind::disabled) return;
    if (item.kind == MenuItem::Kind::adjust) {
        if (withKeyboard) editValue(popup, index);
        else reapplyValue(popup, page.actions[page.results[index]]);
        return;
    }
    if (&popup == mainPopup.get() && item.kind != MenuItem::Kind::submenu) closeSidePopup();
    if (withKeyboard || item.kind != MenuItem::Kind::command) page.selected = index;
    else page.selected.reset();
    if (item.kind == MenuItem::Kind::submenu) {
        showCategory(popup, page.actions[page.results[index]].group, withKeyboard);
    } else if (item.kind == MenuItem::Kind::source) {
        const auto arguments = item.arguments;
        const auto title = item.label;
        popup.pages.emplace_back(popup.nextPage++, withKeyboard, title);
        popup.page().message = "Loading…";
        popup.hovered.reset();
        queryPopup(activePopup, arguments);
        fitPopup(popup);
        render(popup);
    } else if (item.kind == MenuItem::Kind::command) {
        const bool keepOpen = item.keepParentOpen;
        launch(item.arguments, commandTarget(popup, page.actions[page.results[index]]), keepOpen);
    } else if (item.kind == MenuItem::Kind::countryCode) {
        popup.editingCountry = true;
        popup.hovered.reset();
        fitPopup(popup);
        render(popup);
    }
}

std::unique_ptr<WaylandMenu::State::CommandTarget> WaylandMenu::State::commandTarget(const Popup& popup, const ActionRow& row) const {
    if (!row.provider) return {};
    return std::make_unique<CommandTarget>(
        &popup == activePopup.get() ? activePopup : mainPopup, popup.page().id, *row.provider, row.adjustment);
}

void WaylandMenu::State::refreshTarget(const CommandTarget& target) {
    const auto popup = target.popup.lock();
    if (!popup) return;
    const auto page = std::ranges::find(popup->pages, target.pageId, &MenuPage::id);
    if (page == popup->pages.end()) return;
    auto& provider = page->providers[target.provider];
    // A query already running may have read the value before the command changed it.
    if (provider.pending) {
        provider.outdated = true;
    } else {
        provider.nextQuery = 0;
        popup->owner.refreshStatus();
    }
}

void WaylandMenu::State::launch(std::vector<std::string> arguments, std::unique_ptr<CommandTarget> target, bool keepOpen) {
    if (keepOpen) render(*activePopup);
    else closePopup();
    wl_display_flush(display);
    const auto argv = commandArgs(arguments);
    GError* error = nullptr;
    auto* process = g_subprocess_newv(argv.data(), G_SUBPROCESS_FLAGS_NONE, &error);
    if (process) {
        if (keepOpen && target) {
            g_subprocess_wait_async(process, nullptr, [](GObject* object, GAsyncResult* result, gpointer data) {
                const std::unique_ptr<CommandTarget> target(static_cast<CommandTarget*>(data));
                g_subprocess_wait_finish(G_SUBPROCESS(object), result, nullptr);
                refreshTarget(*target);
            }, target.release());
        }
        g_object_unref(process);
    } else {
        std::cerr << "Cannot launch " << arguments.front() << ": " << error->message << '\n';
        g_error_free(error);
    }
}

void WaylandMenu::State::adjust(Popup& popup, std::size_t index, int direction) {
    stopEditingValue(popup);
    const auto& page = popup.page();
    const auto& row = page.actions[page.results[index]];
    auto& pending = row.adjustment->pending;
    pending = std::clamp(pending + direction, -maxPendingSteps, maxPendingSteps);
    runAdjustment(commandTarget(popup, row));
}

void WaylandMenu::State::runAdjustment(std::unique_ptr<CommandTarget> target) {
    auto& adjustment = *target->adjustment;
    if (adjustment.running || !adjustment.waiting()) return;
    adjustment.reapply = false;
    const int change = std::exchange(adjustment.pending, 0) * adjustment.step;
    auto arguments = adjustment.arguments;
    if (const auto entered = std::exchange(adjustment.entered, std::nullopt)) {
        arguments.push_back(std::to_string(std::clamp(*entered + change, adjustment.minimum, adjustment.maximum)));
    } else {
        // A change wider than the range has no further effect, and the command may reject it.
        const int span = adjustment.maximum - adjustment.minimum;
        const int limited = std::clamp(change, -span, span);
        arguments.push_back((limited >= 0 ? "+" : "") + std::to_string(limited));
    }
    const auto argv = commandArgs(arguments);
    GError* error = nullptr;
    auto* process = g_subprocess_newv(argv.data(), G_SUBPROCESS_FLAGS_NONE, &error);
    if (!process) {
        std::cerr << "Cannot launch " << arguments.front() << ": " << error->message << '\n';
        g_error_free(error);
        return;
    }
    adjustment.running = true;
    g_subprocess_wait_async(process, nullptr, [](GObject* object, GAsyncResult* result, gpointer data) {
        std::unique_ptr<CommandTarget> target(static_cast<CommandTarget*>(data));
        auto* process = G_SUBPROCESS(object);
        const bool success = g_subprocess_wait_finish(process, result, nullptr) && g_subprocess_get_successful(process);
        target->adjustment->running = false;
        // Do not repeat a failing command for the changes that were waiting.
        if (!success) {
            target->adjustment->pending = 0;
            target->adjustment->entered.reset();
            target->adjustment->reapply = false;
        }
        // Finish the waiting changes even if the menu has been closed.
        if (target->adjustment->waiting()) runAdjustment(std::move(target));
        else refreshTarget(*target);
    }, target.release());
    g_object_unref(process);
}

// Send a change of +0, which lets the command return to its current value.
void WaylandMenu::State::reapplyValue(const Popup& popup, const ActionRow& row) {
    row.adjustment->reapply = true;
    runAdjustment(commandTarget(popup, row));
}

void WaylandMenu::State::editValue(Popup& popup, std::size_t index) {
    const auto action = popup.page().results[index];
    if (popup.editedAction == action) return;
    popup.editedAction = action;
    popup.valueInput.clear();
    render(popup);
}

void WaylandMenu::State::stopEditingValue(Popup& popup) {
    if (!popup.editedAction) return;
    popup.editedAction.reset();
    popup.valueInput.clear();
    render(popup);
}

void WaylandMenu::State::submitValue(Popup& popup) {
    const auto& row = popup.page().actions[*popup.editedAction];
    const auto input = popup.valueInput;
    stopEditingValue(popup);
    int value;
    if (std::from_chars(input.data(), input.data() + input.size(), value).ec != std::errc{}) {
        reapplyValue(popup, row);
        return;
    }
    // A typed value replaces the steps that have not been sent yet.
    row.adjustment->pending = 0;
    row.adjustment->entered = value;
    runAdjustment(commandTarget(popup, row));
}

bool WaylandMenu::State::editValueKey(Popup& popup, xkb_keysym_t symbol) {
    std::optional<char> digit;
    if (symbol >= XKB_KEY_0 && symbol <= XKB_KEY_9) digit = static_cast<char>('0' + symbol - XKB_KEY_0);
    else if (symbol >= XKB_KEY_KP_0 && symbol <= XKB_KEY_KP_9) digit = static_cast<char>('0' + symbol - XKB_KEY_KP_0);
    // Typing on a selected row starts editing its value.
    if (digit && !popup.editedAction && adjustmentSelected(popup)) editValue(popup, *popup.page().selected);
    if (!popup.editedAction) return false;
    if (digit) {
        const auto limit = std::to_string(popup.page().actions[*popup.editedAction].item.maximum).size();
        if (popup.valueInput.size() >= limit) return true;
        popup.valueInput.push_back(*digit);
        render(popup);
        return true;
    }
    switch (symbol) {
    case XKB_KEY_Return:
    case XKB_KEY_KP_Enter: submitValue(popup); return true;
    case XKB_KEY_Escape: stopEditingValue(popup); return true;
    case XKB_KEY_BackSpace:
        if (!popup.valueInput.empty()) popup.valueInput.pop_back();
        render(popup);
        return true;
    case XKB_KEY_Up:
    case XKB_KEY_Down: stopEditingValue(popup); return false;
    default: return true;
    }
}

void WaylandMenu::State::submitCountry(Popup& popup) {
    if (popup.countryCode.size() != 2) return;
    const auto& page = popup.page();
    const auto& item = page.actions[page.results[*page.selected]].item;
    auto arguments = item.arguments;
    auto target = commandTarget(popup, page.actions[page.results[*page.selected]]);
    arguments.push_back(std::move(popup.countryCode));
    popup.countryCode.clear();
    popup.editingCountry = false;
    if (item.keepParentOpen) fitPopup(popup);
    launch(std::move(arguments), std::move(target), item.keepParentOpen);
}

void WaylandMenu::State::editCountryCode(Popup& popup, xkb_keysym_t symbol) {
    if (symbol == XKB_KEY_Escape) {
        goBack(popup);
        return;
    }
    if (symbol == XKB_KEY_Return || symbol == XKB_KEY_KP_Enter) {
        submitCountry(popup);
        return;
    }
    if (symbol == XKB_KEY_BackSpace) {
        if (!popup.countryCode.empty()) popup.countryCode.pop_back();
    } else if (popup.countryCode.size() < 2
        && ((symbol >= XKB_KEY_a && symbol <= XKB_KEY_z) || (symbol >= XKB_KEY_A && symbol <= XKB_KEY_Z))) {
        popup.countryCode.push_back(static_cast<char>(symbol >= XKB_KEY_a ? symbol - XKB_KEY_a + 'A' : symbol));
    } else {
        return;
    }
    render(popup);
}

void WaylandMenu::State::button(std::uint32_t serial, std::uint32_t button, bool pressed) {
    if (pressed) stopKeyRepeat();
    if (!activePopup) {
        if (keyboardOutput || button != BTN_RIGHT || !pressed) return;
        const auto output = std::ranges::find_if(outputs, [&](const auto& output) { return output->surface == pointerSurface; });
        if (output != outputs.end()) openRoot(**output, serial);
        return;
    }

    auto* target = popupUnderPointer();
    if (!target) {
        if (pressed) closePopup();
        return;
    }
    if (button != BTN_LEFT) return;
    auto& popup = *target;
    const auto hit = targetUnderPointer(popup);
    if (pressed) {
        const auto edited = activePopup->editedAction;
        const bool sameValue = edited && &popup == activePopup.get() && hit && hit->kind == PointerTarget::Kind::value
            && popup.page().results[hit->index] == edited;
        if (!sameValue) stopEditingValue(*activePopup);
        popup.pressedTarget = hit;
        return;
    }
    const auto pressedTarget = std::exchange(popup.pressedTarget, std::nullopt);
    if (!hit || hit != pressedTarget) return;
    switch (hit->kind) {
    case PointerTarget::Kind::action: select(popup, hit->index, false); break;
    case PointerTarget::Kind::back: goBack(popup); break;
    case PointerTarget::Kind::run: submitCountry(popup); break;
    case PointerTarget::Kind::decrease: adjust(popup, hit->index, -1); break;
    case PointerTarget::Kind::increase: adjust(popup, hit->index, 1); break;
    case PointerTarget::Kind::value: editValue(popup, hit->index); break;
    }
}

void WaylandMenu::State::revealSelection(Popup& popup) {
    auto& page = popup.page();
    const auto rows = popup.visibleRows();
    if (!rows) return;
    page.first = std::min(page.first, page.results.size() - rows);
    if (!page.selected) return;
    if (*page.selected < page.first) page.first = *page.selected;
    else if (*page.selected >= page.first + rows) page.first = *page.selected + 1 - rows;
}

void WaylandMenu::State::navigate(Popup& popup, int direction, bool boundary) {
    auto& page = popup.page();
    auto index = direction > 0 ? -1 : static_cast<int>(page.results.size());
    if (page.selected && !boundary) index = static_cast<int>(*page.selected);
    do {
        index += direction;
        if (index < 0 || index >= static_cast<int>(page.results.size())) return;
    } while (page.actions[page.results[index]].item.kind == MenuItem::Kind::disabled);
    page.selected = static_cast<std::size_t>(index);
    revealSelection(popup);
    render(popup);
    refreshStatus();
}

bool WaylandMenu::State::adjustmentSelected(const Popup& popup) const {
    const auto& page = popup.page();
    return page.selected && page.actions[page.results[*page.selected]].item.kind == MenuItem::Kind::adjust;
}

void WaylandMenu::State::key(xkb_keysym_t symbol) {
    if (!activePopup) return;
    auto& popup = *activePopup;
    popup.hovered.reset();
    popup.pressedTarget.reset();
    if (popup.editingCountry) {
        editCountryCode(popup, symbol);
        return;
    }
    if (editValueKey(popup, symbol)) return;
    const auto& page = popup.page();
    if ((symbol == XKB_KEY_Left || symbol == XKB_KEY_Right) && adjustmentSelected(popup)) {
        // While a key is held, take one step for each completed command.
        if (repeatingKey && page.actions[page.results[*page.selected]].adjustment->running) return;
        adjust(popup, *page.selected, symbol == XKB_KEY_Right ? 1 : -1);
        return;
    }
    switch (symbol) {
    case XKB_KEY_Escape: goBack(popup); return;
    case XKB_KEY_Down:
    case XKB_KEY_Up:
        navigate(popup, symbol == XKB_KEY_Down ? 1 : -1);
        return;
    case XKB_KEY_Left:
    case XKB_KEY_BackSpace:
        if (popup.parent || popup.hasBackHeader()) goBack(popup);
        return;
    case XKB_KEY_Right:
        if (page.selected && page.actions[page.results[*page.selected]].item.kind == MenuItem::Kind::submenu) {
            select(popup, *page.selected, true);
        }
        return;
    case XKB_KEY_Home:
    case XKB_KEY_End:
        navigate(popup, symbol == XKB_KEY_Home ? 1 : -1, true);
        return;
    case XKB_KEY_Return:
    case XKB_KEY_KP_Enter:
        if (page.selected) select(popup, *page.selected, true);
        return;
    default: return;
    }
}

bool WaylandMenu::State::canRepeatKey() const {
    if (!activePopup) return false;
    if (activePopup->editingCountry) {
        return repeatSymbol == XKB_KEY_BackSpace && !activePopup->countryCode.empty();
    }
    if (activePopup->editedAction) return repeatSymbol == XKB_KEY_BackSpace && !activePopup->valueInput.empty();
    if (repeatSymbol == XKB_KEY_Left || repeatSymbol == XKB_KEY_Right) return adjustmentSelected(*activePopup);
    return activePopup->visibleRows() > 0
        && (repeatSymbol == XKB_KEY_Up || repeatSymbol == XKB_KEY_Down);
}

void WaylandMenu::State::stopKeyRepeat() {
    if (repeatTimer) g_source_remove(std::exchange(repeatTimer, 0));
    repeatingKey.reset();
    repeatSymbol = XKB_KEY_NoSymbol;
}

void WaylandMenu::State::startKeyRepeat(std::uint32_t keycode, xkb_keysym_t symbol) {
    repeatSymbol = symbol;
    if (repeatRate <= 0 || !canRepeatKey()) return;
    repeatingKey = keycode;
    repeatTimer = g_timeout_add(std::max(1, repeatDelay), [](gpointer data) -> gboolean {
        auto& self = *static_cast<State*>(data);
        self.repeatTimer = 0;
        if (!self.canRepeatKey()) return G_SOURCE_REMOVE;
        self.key(self.repeatSymbol);
        if (self.canRepeatKey()) {
            self.repeatTimer = g_timeout_add(std::max(1, 1000 / self.repeatRate), [](gpointer data) -> gboolean {
                auto& self = *static_cast<State*>(data);
                if (self.canRepeatKey()) self.key(self.repeatSymbol);
                if (self.canRepeatKey()) return G_SOURCE_CONTINUE;
                self.repeatTimer = 0;
                return G_SOURCE_REMOVE;
            }, &self);
        }
        return G_SOURCE_REMOVE;
    }, this);
}

void WaylandMenu::State::updateSeat(std::uint32_t capabilities) {
    if ((capabilities & WL_SEAT_CAPABILITY_POINTER) && !pointer) {
        pointer = wl_seat_get_pointer(seat);
        if (cursorManager) cursor = wp_cursor_shape_manager_v1_get_pointer(cursorManager, pointer);
        static const wl_pointer_listener listener{
            .enter = [](void* data, wl_pointer*, std::uint32_t serial, wl_surface* surface, wl_fixed_t x, wl_fixed_t y) {
                auto& self = *static_cast<State*>(data);
                if (self.cursor) wp_cursor_shape_device_v1_set_shape(self.cursor, serial, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT);
                self.pointerSurface = surface;
                self.pointerX = wl_fixed_to_double(x);
                self.pointerY = wl_fixed_to_double(y);
                self.wheel = 0;
                self.hover();
            },
            .leave = [](void* data, wl_pointer*, std::uint32_t, wl_surface* surface) {
                auto& self = *static_cast<State*>(data);
                if (self.pointerSurface == surface) {
                    auto* popup = self.popupUnderPointer();
                    self.pointerSurface = nullptr;
                    if (popup) {
                        popup->pressedTarget.reset();
                        if (popup->hovered) {
                            popup->hovered.reset();
                            self.render(*popup);
                        }
                    }
                }
            },
            .motion = [](void* data, wl_pointer*, std::uint32_t, wl_fixed_t x, wl_fixed_t y) {
                auto& self = *static_cast<State*>(data);
                self.pointerX = wl_fixed_to_double(x);
                self.pointerY = wl_fixed_to_double(y);
                self.hover();
            },
            .button = [](void* data, wl_pointer*, std::uint32_t serial, std::uint32_t, std::uint32_t button, std::uint32_t state) {
                static_cast<State*>(data)->button(serial, button, state == WL_POINTER_BUTTON_STATE_PRESSED);
            },
            .axis = [](void* data, wl_pointer*, std::uint32_t, std::uint32_t axis, wl_fixed_t value) {
                auto& self = *static_cast<State*>(data);
                if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL) return;
                if (auto* popup = self.popupUnderPointer()) {
                    self.wheel += wl_fixed_to_double(value);
                    if (std::abs(self.wheel) >= 8) {
                        self.scroll(*popup, self.wheel > 0 ? 1 : -1);
                        self.wheel = 0;
                    }
                }
            },
            .frame = [](void*, wl_pointer*) {},
            .axis_source = [](void*, wl_pointer*, std::uint32_t) {},
            .axis_stop = [](void*, wl_pointer*, std::uint32_t, std::uint32_t) {},
            .axis_discrete = [](void*, wl_pointer*, std::uint32_t, int) {},
            .axis_value120 = nullptr,
            .axis_relative_direction = nullptr,
#ifdef WL_POINTER_WARP_SINCE_VERSION
            .warp = nullptr,
#endif
        };
        wl_pointer_add_listener(pointer, &listener, this);
    } else if (!(capabilities & WL_SEAT_CAPABILITY_POINTER) && pointer) {
        if (cursor) wp_cursor_shape_device_v1_destroy(std::exchange(cursor, nullptr));
        if (wl_pointer_get_version(pointer) >= WL_POINTER_RELEASE_SINCE_VERSION) wl_pointer_release(pointer);
        else wl_pointer_destroy(pointer);
        pointer = nullptr;
        pointerSurface = nullptr;
        closePopup();
    }

    if ((capabilities & WL_SEAT_CAPABILITY_KEYBOARD) && !keyboard) {
        keyboard = wl_seat_get_keyboard(seat);
        static const wl_keyboard_listener listener{
            .keymap = [](void* data, wl_keyboard*, std::uint32_t format, int fd, std::uint32_t size) {
                auto& self = *static_cast<State*>(data);
                if (self.keyContext && format == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 && size > 0) {
                    void* map = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
                    if (map != MAP_FAILED) {
                        auto* layout = xkb_keymap_new_from_buffer(self.keyContext, static_cast<const char*>(map), size - 1,
                            XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
                        munmap(map, size);
                        if (layout) {
                            if (self.keys) xkb_state_unref(self.keys);
                            self.keys = xkb_state_new(layout);
                            xkb_keymap_unref(layout);
                        }
                    }
                }
                close(fd);
            },
            .enter = [](void*, wl_keyboard*, std::uint32_t, wl_surface*, wl_array*) {},
            .leave = [](void* data, wl_keyboard*, std::uint32_t, wl_surface*) {
                static_cast<State*>(data)->stopKeyRepeat();
            },
            .key = [](void* data, wl_keyboard*, std::uint32_t, std::uint32_t, std::uint32_t key, std::uint32_t state) {
                auto& self = *static_cast<State*>(data);
                if (state == WL_KEYBOARD_KEY_STATE_RELEASED) {
                    if (self.repeatingKey == key) self.stopKeyRepeat();
                    return;
                }
                if (!self.keys || state != WL_KEYBOARD_KEY_STATE_PRESSED) return;
                self.stopKeyRepeat();
                const auto symbol = xkb_state_key_get_one_sym(self.keys, key + 8);
                self.key(symbol);
                self.startKeyRepeat(key, symbol);
            },
            .modifiers = [](void* data, wl_keyboard*, std::uint32_t, std::uint32_t depressed, std::uint32_t latched,
                            std::uint32_t locked, std::uint32_t group) {
                if (auto* keys = static_cast<State*>(data)->keys) xkb_state_update_mask(keys, depressed, latched, locked, 0, 0, group);
            },
            .repeat_info = [](void* data, wl_keyboard*, int rate, int delay) {
                auto& self = *static_cast<State*>(data);
                self.stopKeyRepeat();
                self.repeatRate = rate;
                self.repeatDelay = delay;
            },
        };
        wl_keyboard_add_listener(keyboard, &listener, this);
    } else if (!(capabilities & WL_SEAT_CAPABILITY_KEYBOARD) && keyboard) {
        stopKeyRepeat();
        repeatRate = 0;
        if (wl_keyboard_get_version(keyboard) >= WL_KEYBOARD_RELEASE_SINCE_VERSION) wl_keyboard_release(keyboard);
        else wl_keyboard_destroy(keyboard);
        keyboard = nullptr;
        if (keys) xkb_state_unref(std::exchange(keys, nullptr));
    }
}

WaylandMenu::WaylandMenu(wl_display* display, std::vector<MenuItem> items, std::filesystem::path palettePath)
    : state(std::make_unique<State>(display, std::move(items), std::move(palettePath))) {}
WaylandMenu::~WaylandMenu() = default;
bool WaylandMenu::prepare(bool waitForOutputs) { return state->prepare(waitForOutputs); }
bool WaylandMenu::start(GApplication* application) { return state->start(application); }
void WaylandMenu::openKeyboard() { state->openKeyboard(); }
bool WaylandMenu::failed() const { return state->broken; }
