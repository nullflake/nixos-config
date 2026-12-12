#include "waylandMenu.hpp"

#include "cursorShape.h"
#include "fractionalScale.h"
#include "layerShell.h"
#include "viewporter.h"
#include "xdgShell.h"

#include <algorithm>
#include <cerrno>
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
constexpr int rowHeight = 30;
constexpr int padding = 5;
constexpr int inset = 12;
constexpr int fontSize = 14;
constexpr int scaleUnits = 120;
constexpr int defaultWidth = 150;
constexpr int statusColumnWidth = 105;
constexpr int statusGap = 8;
constexpr char countryCodeHint[] = "Country code · e.g. DE";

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

MenuItem placeholder(const char* label) {
    MenuItem item;
    item.label = label;
    return item;
}

bool branches(const MenuItem& item) {
    return item.kind == MenuItem::Kind::submenu || item.kind == MenuItem::Kind::source;
}
} // namespace

struct WaylandMenu::State {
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
        std::vector<MenuItem> items;
        std::vector<std::string> statusSource;
        // Descendants share their nearest status provider and close before it.
        Popup* statusOwner = nullptr;
        std::optional<MenuStatus> status;
        guint statusTimer = 0;
        bool statusPending = false;
        wl_surface* surface = nullptr;
        xdg_surface* shellSurface = nullptr;
        xdg_popup* popup = nullptr;
        wp_viewport* viewport = nullptr;
        wp_fractional_scale_v1* fractional = nullptr;
        std::optional<std::size_t> selected;
        std::optional<std::size_t> editing;
        std::string countryCode;
        std::size_t first = 0;
        int width = 0;
        int height = 0;
        int anchorX = 0;
        int anchorY = 0;
        int anchorWidth = 1;
        int anchorHeight = 1;
        bool child = false;
        bool opensLeft = false;
        bool configured = false;
        std::uint32_t scale = 0;

        Popup(State& state, Output& monitor, std::vector<MenuItem> entries)
            : owner(state), output(monitor), items(std::move(entries)) {}
        ~Popup();
        int rowLimit() const;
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
        GSubprocess* process = nullptr;
        GCancellable* cancellation = nullptr;
        guint timeout = 0;

        ~PopupQuery() {
            if (timeout) g_source_remove(timeout);
            g_clear_object(&process);
            g_clear_object(&cancellation);
        }
    };

    wl_display* display;
    std::vector<MenuItem> items;
    std::filesystem::path palettePath;
    Palette palette;
    std::optional<std::filesystem::file_time_type> paletteModified;
    GApplication* app = nullptr;
    GSource* source = nullptr;
    guint hoverTimer = 0;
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
    std::vector<std::shared_ptr<Popup>> popups;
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
    int menuWidth(const Popup& popup) const;
    void render(Popup& popup);
    void useBuffer(wl_surface* surface, std::unique_ptr<Pixels> pixels);
    xdg_positioner* positioner(const Popup& popup);
    void openRoot(Output& output, std::uint32_t serial);
    void openChild(std::size_t depth, std::size_t index);
    void closeFrom(std::size_t depth);
    void setRootInteractive(Output& output, bool active);
    void showPopup(const std::shared_ptr<Popup>& popup, Popup* parent, std::uint32_t serial);
    void replaceItems(Popup& popup, std::vector<MenuItem> entries);
    void updateStatus(Popup& popup, MenuStatus status);
    void queryPopup(const std::shared_ptr<Popup>& popup, const std::vector<std::string>& arguments);
    std::size_t depthOf(const Popup& popup) const;
    std::optional<std::size_t> popupUnderPointer() const;
    std::optional<std::size_t> itemUnderPointer(const Popup& popup) const;
    void hover();
    void cancelHover();
    void scroll(Popup& popup, int direction);
    void button(std::uint32_t serial, std::uint32_t button, bool pressed);
    void select(std::size_t depth, std::size_t index);
    void launch(std::vector<std::string> arguments, std::size_t closeDepth);
    void editCountryCode(Popup& popup, xkb_keysym_t symbol);
    void navigate(Popup& popup, int direction, bool boundary = false);
    void key(xkb_keysym_t symbol);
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

int WaylandMenu::State::Popup::rowLimit() const {
    return std::max(1, (output.height - 2 * padding) / rowHeight);
}

std::size_t WaylandMenu::State::Popup::visibleRows() const {
    return std::min(items.size(), static_cast<std::size_t>(std::max(1, (height - 2 * padding) / rowHeight)));
}

WaylandMenu::State::~State() {
    if (source) {
        auto* eventSource = reinterpret_cast<Source*>(source);
        if (eventSource->reading) wl_display_cancel_read(display);
        g_source_destroy(source);
        g_source_unref(source);
    }
    cancelHover();
    while (!popups.empty()) popups.pop_back();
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
                for (auto& popup : output.owner.popups) {
                    if (&popup->output == &output && popup->scale == 0) output.owner.render(*popup);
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
    if (!popups.empty() && &popups.front()->output == removed->get()) closeFrom(0);
    if (pointerSurface == (*removed)->surface) pointerSurface = nullptr;
    outputs.erase(removed);
}

void WaylandMenu::State::createRoot(Output& output) {
    output.surface = wl_compositor_create_surface(compositor);
    output.layer = zwlr_layer_shell_v1_get_layer_surface(
        layerShell, output.surface, output.handle, ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM, "context-menu");
    if (transparent) output.viewport = wp_viewporter_get_viewport(viewporter, output.surface);

    static const zwlr_layer_surface_v1_listener listener{
        .configure = [](void* data, zwlr_layer_surface_v1*, std::uint32_t serial, std::uint32_t width, std::uint32_t height) {
            auto& output = *static_cast<Output*>(data);
            output.owner.rootConfigured(output, serial, static_cast<int>(width), static_cast<int>(height));
        },
        .closed = [](void* data, zwlr_layer_surface_v1*) {
            auto& output = *static_cast<Output*>(data);
            output.owner.removeOutput(output.name);
        },
    };
    zwlr_layer_surface_v1_add_listener(output.layer, &listener, &output);
    zwlr_layer_surface_v1_set_anchor(output.layer, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM
        | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_size(output.layer, 0, 0);
    zwlr_layer_surface_v1_set_exclusive_zone(output.layer, -1);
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
    if (!popups.empty() && &popups.front()->output == &output) closeFrom(0);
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

int WaylandMenu::State::menuWidth(const Popup& popup) const {
    auto* context = pango_font_map_create_context(pango_cairo_font_map_get_default());
    auto* layout = pango_layout_new(context);
    pango_layout_set_font_description(layout, font);
    pango_layout_set_single_paragraph_mode(layout, true);

    int width = defaultWidth;
    for (const auto& item : popup.items) {
        pango_layout_set_text(layout, item.label.c_str(), -1);
        int textWidth;
        pango_layout_get_pixel_size(layout, &textWidth, nullptr);
        if (item.kind == MenuItem::Kind::countryCode) {
            pango_layout_set_text(layout, countryCodeHint, -1);
            int hintWidth;
            pango_layout_get_pixel_size(layout, &hintWidth, nullptr);
            // Keep room for glyph rounding when the hint is rendered at fractional scale.
            textWidth = std::max(textWidth, hintWidth + 2 * padding);
        }
        // Reserve space only on rows with status and keep it stable during updates.
        const int statusSpace = item.statusKey.empty() ? 0 : statusColumnWidth + statusGap;
        width = std::max(width, textWidth + 2 * inset + statusSpace + (branches(item) ? 18 : 0));
    }
    g_object_unref(layout);
    g_object_unref(context);
    return std::min(width, popup.output.width);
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
    constexpr double radius = 7;
    const double right = popup.width - 0.5;
    const double bottom = popup.height - 0.5;
    cairo_new_sub_path(paint);
    cairo_arc(paint, right - radius, 0.5 + radius, radius, -G_PI / 2, 0);
    cairo_arc(paint, right - radius, bottom - radius, radius, 0, G_PI / 2);
    cairo_arc(paint, 0.5 + radius, bottom - radius, radius, G_PI / 2, G_PI);
    cairo_arc(paint, 0.5 + radius, 0.5 + radius, radius, G_PI, 1.5 * G_PI);
    cairo_close_path(paint);
    color(paint, palette.background);
    cairo_fill_preserve(paint);
    color(paint, palette.foreground, 0.18);
    cairo_set_line_width(paint, 1);
    cairo_stroke(paint);

    auto* layout = pango_cairo_create_layout(paint);
    pango_layout_set_font_description(layout, font);
    pango_layout_set_single_paragraph_mode(layout, true);
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);

    for (std::size_t row = 0; row < popup.visibleRows() && row + popup.first < popup.items.size(); ++row) {
        const auto index = row + popup.first;
        const auto& item = popup.items[index];
        const int y = padding + static_cast<int>(row) * rowHeight;
        const bool editing = popup.editing == index;
        if (popup.selected == index) {
            color(paint, palette.highlight);
            cairo_rectangle(paint, padding, y, popup.width - 2 * padding, rowHeight);
            cairo_fill(paint);
        }
        if (editing) {
            color(paint, palette.foreground, 0.55);
            cairo_set_line_width(paint, 1);
            cairo_rectangle(paint, padding + 0.5, y + 0.5, popup.width - 2 * padding - 1, rowHeight - 1);
            cairo_stroke(paint);
        }

        const bool submenu = branches(item);
        const bool disabled = item.kind == MenuItem::Kind::disabled && item.statusKey.empty();
        color(paint, palette.foreground, disabled ? 0.5 : 1);
        const int rowWidth = std::max(2, popup.width - 2 * inset - (submenu ? 18 : 0));
        const int statusWidth = item.statusKey.empty() ? 0 : std::min(statusColumnWidth, rowWidth * 2 / 3);
        const int labelWidth = std::max(1, rowWidth - statusWidth - (statusWidth ? statusGap : 0));
        pango_layout_set_alignment(layout, PANGO_ALIGN_LEFT);
        pango_layout_set_width(layout, labelWidth * PANGO_SCALE);
        std::string text;
        if (editing) {
            text = popup.countryCode.empty() ? countryCodeHint : "Country code · " + popup.countryCode;
        }
        pango_layout_set_text(layout, text.empty() ? item.label.c_str() : text.c_str(), -1);
        PangoRectangle logical;
        pango_layout_get_extents(layout, nullptr, &logical);
        const auto baseline = pango_layout_get_baseline(layout) / double(PANGO_SCALE);
        double textX = inset;
        double textY = y + (rowHeight - logical.height / double(PANGO_SCALE)) / 2
            - logical.y / double(PANGO_SCALE) + baseline;
        // Snap the baseline in buffer pixels, including on fractional-scale outputs.
        cairo_user_to_device(paint, &textX, &textY);
        textX = std::round(textX);
        textY = std::round(textY);
        cairo_device_to_user(paint, &textX, &textY);
        cairo_move_to(paint, textX, textY - baseline);
        pango_cairo_show_layout(paint, layout);
        if (statusWidth) {
            const char* statusText = "Checking…";
            if (popup.statusOwner && popup.statusOwner->status) {
                const auto& statuses = *popup.statusOwner->status;
                const auto status = statuses.find(item.statusKey);
                statusText = status == statuses.end() ? "Unavailable" : status->second.c_str();
            }
            color(paint, palette.foreground, 0.72);
            pango_layout_set_alignment(layout, PANGO_ALIGN_RIGHT);
            pango_layout_set_width(layout, statusWidth * PANGO_SCALE);
            pango_layout_set_text(layout, statusText, -1);
            cairo_move_to(paint, textX + rowWidth - statusWidth, textY - baseline);
            pango_cairo_show_layout(paint, layout);
            color(paint, palette.foreground);
        }
        if (submenu) {
            const double mid = y + rowHeight / 2.0;
            cairo_move_to(paint, popup.width - 16, mid - 4);
            cairo_line_to(paint, popup.width - 12, mid);
            cairo_line_to(paint, popup.width - 16, mid + 4);
            cairo_set_line_width(paint, 1.5);
            cairo_stroke(paint);
        }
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

xdg_positioner* WaylandMenu::State::positioner(const Popup& popup) {
    auto* position = xdg_wm_base_create_positioner(shell);
    xdg_positioner_set_size(position, popup.width, popup.height);
    xdg_positioner_set_anchor_rect(position, popup.anchorX, popup.anchorY, popup.anchorWidth, popup.anchorHeight);
    if (popup.opensLeft) {
        xdg_positioner_set_anchor(position, XDG_POSITIONER_ANCHOR_TOP_LEFT);
        xdg_positioner_set_gravity(position, XDG_POSITIONER_GRAVITY_BOTTOM_LEFT);
    } else {
        xdg_positioner_set_anchor(position, popup.child ? XDG_POSITIONER_ANCHOR_TOP_RIGHT : XDG_POSITIONER_ANCHOR_BOTTOM_RIGHT);
        xdg_positioner_set_gravity(position, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
    }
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
    closeFrom(0);
    refreshPalette();
    auto root = std::make_shared<Popup>(*this, output, items);
    root->anchorX = std::clamp(static_cast<int>(pointerX), 0, output.width - 1);
    root->anchorY = std::clamp(static_cast<int>(pointerY), 0, output.height - 1);
    showPopup(root, nullptr, serial);
    setRootInteractive(output, true);
}

void WaylandMenu::State::showPopup(const std::shared_ptr<Popup>& popup, Popup* parent, std::uint32_t serial) {
    if (popup->items.empty()) popup->items.push_back(placeholder("No items"));
    popup->width = menuWidth(*popup);
    popup->height = std::min(popup->rowLimit(), static_cast<int>(popup->items.size())) * rowHeight + 2 * padding;
    popup->surface = wl_compositor_create_surface(compositor);
    popup->shellSurface = xdg_wm_base_get_xdg_surface(shell, popup->surface);
    auto* geometry = positioner(*popup);
    popup->popup = xdg_surface_get_popup(popup->shellSurface, parent ? parent->shellSurface : nullptr, geometry);
    xdg_positioner_destroy(geometry);
    if (!parent) {
        zwlr_layer_surface_v1_get_popup(popup->output.layer, popup->popup);
        xdg_popup_grab(popup->popup, seat, serial);
    }

    static const xdg_popup_listener popupListener{
        .configure = [](void* data, xdg_popup*, int x, int, int width, int height) {
            auto& popup = *static_cast<Popup*>(data);
            // Use the direction the compositor chose, including a flip at the screen edge.
            if (popup.child && x != 0) popup.opensLeft = x < 0;
            popup.width = width;
            popup.height = height;
        },
        .popup_done = [](void* data, xdg_popup*) {
            auto& popup = *static_cast<Popup*>(data);
            popup.owner.closeFrom(popup.owner.depthOf(popup));
        },
        .repositioned = [](void*, xdg_popup*, std::uint32_t) {},
    };
    static const xdg_surface_listener surfaceListener{
        .configure = [](void* data, xdg_surface* surface, std::uint32_t serial) {
            auto& popup = *static_cast<Popup*>(data);
            xdg_surface_ack_configure(surface, serial);
            xdg_surface_set_window_geometry(surface, 0, 0, popup.width, popup.height);
            popup.configured = true;
            popup.owner.render(popup);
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
    popups.push_back(popup);
    wl_surface_commit(popup->surface);
}

void WaylandMenu::State::closeFrom(std::size_t depth) {
    if (depth >= popups.size()) return;
    cancelHover();
    auto& output = popups.front()->output;
    while (popups.size() > depth) {
        if (pointerSurface == popups.back()->surface) pointerSurface = nullptr;
        popups.pop_back();
    }
    if (depth == 0) setRootInteractive(output, false);
}

std::size_t WaylandMenu::State::depthOf(const Popup& popup) const {
    return std::ranges::find_if(popups, [&](const auto& entry) { return entry.get() == &popup; }) - popups.begin();
}

std::optional<std::size_t> WaylandMenu::State::popupUnderPointer() const {
    const auto it = std::ranges::find_if(popups, [&](const auto& popup) { return popup->surface == pointerSurface; });
    if (it == popups.end()) return std::nullopt;
    return it - popups.begin();
}

std::optional<std::size_t> WaylandMenu::State::itemUnderPointer(const Popup& popup) const {
    if (pointerX < 0 || pointerX >= popup.width || pointerY < padding) return std::nullopt;
    const auto row = static_cast<std::size_t>((pointerY - padding) / rowHeight);
    if (row >= popup.visibleRows() || popup.first + row >= popup.items.size()) return std::nullopt;
    const auto index = popup.first + row;
    if (popup.items[index].kind == MenuItem::Kind::disabled) return std::nullopt;
    return index;
}

void WaylandMenu::State::openChild(std::size_t depth, std::size_t index) {
    auto& parent = *popups[depth];
    if (parent.selected == index && popups.size() > depth + 1) return;
    closeFrom(depth + 1);
    parent.selected = index;
    const auto& item = parent.items[index];
    auto child = std::make_shared<Popup>(*this, parent.output, item.children);
    child->child = true;
    child->opensLeft = parent.opensLeft;
    // Both horizontal anchor edges matter when the compositor flips the submenu.
    child->anchorWidth = parent.width;
    child->anchorY = padding + static_cast<int>(index - parent.first) * rowHeight;
    child->anchorHeight = rowHeight;
    if (item.kind == MenuItem::Kind::source) child->items = {placeholder("Loading…")};
    child->statusSource = item.statusSource;
    child->statusOwner = child->statusSource.empty() ? parent.statusOwner : child.get();
    showPopup(child, &parent, 0);
    if (item.kind == MenuItem::Kind::source) queryPopup(child, item.arguments);
    if (!child->statusSource.empty()) {
        queryPopup(child, child->statusSource);
        child->statusTimer = g_timeout_add_full(G_PRIORITY_DEFAULT, 1000, [](gpointer data) -> gboolean {
            if (auto popup = static_cast<std::weak_ptr<Popup>*>(data)->lock()) {
                popup->owner.queryPopup(popup, popup->statusSource);
            }
            return G_SOURCE_CONTINUE;
        }, new std::weak_ptr<Popup>(child), [](gpointer data) { delete static_cast<std::weak_ptr<Popup>*>(data); });
    }
}

void WaylandMenu::State::replaceItems(Popup& popup, std::vector<MenuItem> entries) {
    if (entries.empty()) entries.push_back(placeholder("No items"));
    popup.items = std::move(entries);
    popup.first = 0;
    popup.selected.reset();
    const int desiredWidth = menuWidth(popup);
    const int desiredHeight = std::min(popup.rowLimit(), static_cast<int>(popup.items.size())) * rowHeight + 2 * padding;
    if ((desiredWidth != popup.width || desiredHeight != popup.height)
        && xdg_popup_get_version(popup.popup) >= XDG_POPUP_REPOSITION_SINCE_VERSION) {
        const int previousWidth = std::exchange(popup.width, desiredWidth);
        const int previousHeight = std::exchange(popup.height, desiredHeight);
        auto* geometry = positioner(popup);
        popup.width = previousWidth;
        popup.height = previousHeight;
        xdg_popup_reposition(popup.popup, geometry, 1);
        xdg_positioner_destroy(geometry);
        wl_surface_commit(popup.surface);
    }
    render(popup);
}

void WaylandMenu::State::updateStatus(Popup& popup, MenuStatus status) {
    if (popup.status == status) return;
    popup.status = std::move(status);
    for (const auto& open : popups) {
        if (open->statusOwner == &popup && std::ranges::any_of(open->items, [](const auto& item) {
            return !item.statusKey.empty();
        })) render(*open);
    }
}

void WaylandMenu::State::queryPopup(const std::shared_ptr<Popup>& popup, const std::vector<std::string>& arguments) {
    const bool live = !popup->statusSource.empty();
    if (popup->statusPending) return;
    auto load = std::make_unique<PopupQuery>();
    load->popup = popup;
    const auto argv = commandArgs(arguments);
    GError* error = nullptr;
    load->process = g_subprocess_newv(argv.data(), G_SUBPROCESS_FLAGS_STDOUT_PIPE, &error);
    if (!load->process) {
        std::cerr << "Cannot query " << arguments.front() << ": " << error->message << '\n';
        g_error_free(error);
        if (live) updateStatus(*popup, {});
        else replaceItems(*popup, {placeholder("Menu items unavailable")});
        return;
    }
    popup->statusPending = live;
    load->cancellation = g_cancellable_new();
    // A network snapshot allows one second each for NetworkManager and systemd.
    load->timeout = g_timeout_add(live ? 2500 : 750, [](gpointer data) -> gboolean {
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
                const bool success = read && output && g_subprocess_get_successful(load->process);
                if (!popup->statusSource.empty()) {
                    popup->statusPending = false;
                    auto status = success ? readMenuStatus(output) : std::unexpected(std::string("Status command failed"));
                    popup->owner.updateStatus(*popup, status ? std::move(*status) : MenuStatus{});
                } else {
                    auto entries = success ? readSubmenu(output)
                        : std::unexpected(error ? std::string(error->message) : "Submenu command failed");
                    if (entries) {
                        popup->owner.replaceItems(*popup, std::move(*entries));
                    } else {
                        std::cerr << "Cannot load submenu: " << entries.error() << '\n';
                        popup->owner.replaceItems(*popup, {placeholder("Menu items unavailable")});
                    }
                }
            }
            g_free(output);
            g_clear_error(&error);
        }, pending);
}

void WaylandMenu::State::cancelHover() {
    if (hoverTimer) g_source_remove(std::exchange(hoverTimer, 0));
}

void WaylandMenu::State::hover() {
    const auto depth = popupUnderPointer();
    if (!depth) return;
    auto& popup = *popups[*depth];
    if (popups.back()->editing) return;
    const auto item = itemUnderPointer(popup);
    if (popup.selected != item) {
        closeFrom(*depth + 1);
        cancelHover();
        popup.selected = item;
        render(popup);
    }
    if (item && branches(popup.items[*item]) && popups.size() == *depth + 1 && !hoverTimer) {
        hoverTimer = g_timeout_add(180, [](gpointer data) -> gboolean {
            auto& self = *static_cast<State*>(data);
            self.hoverTimer = 0;
            if (const auto depth = self.popupUnderPointer()) {
                if (const auto item = self.itemUnderPointer(*self.popups[*depth])) self.openChild(*depth, *item);
            }
            return G_SOURCE_REMOVE;
        }, this);
    }
}

void WaylandMenu::State::scroll(Popup& popup, int direction) {
    if (popups.back()->editing) return;
    const auto limit = popup.items.size() - popup.visibleRows();
    const auto first = direction > 0 ? std::min(limit, popup.first + 1) : (popup.first > 0 ? popup.first - 1 : 0);
    if (first == popup.first) return;
    closeFrom(depthOf(popup) + 1);
    popup.first = first;
    popup.selected = itemUnderPointer(popup);
    render(popup);
}

void WaylandMenu::State::select(std::size_t depth, std::size_t index) {
    auto& popup = *popups[depth];
    const auto& item = popup.items[index];
    if (popup.editing == index) return;
    if (popup.editing) {
        popup.editing.reset();
        popup.countryCode.clear();
        render(popup);
    }
    if (branches(item)) {
        openChild(depth, index);
    } else if (item.kind == MenuItem::Kind::command) {
        launch(item.arguments, item.keepParentOpen ? depth : 0);
    } else if (item.kind == MenuItem::Kind::countryCode) {
        closeFrom(depth + 1);
        cancelHover();
        popup.selected = index;
        popup.editing = index;
        render(popup);
    }
}

void WaylandMenu::State::launch(std::vector<std::string> arguments, std::size_t closeDepth) {
    closeFrom(closeDepth);
    wl_display_flush(display);
    const auto argv = commandArgs(arguments);
    GError* error = nullptr;
    auto* process = g_subprocess_newv(argv.data(), G_SUBPROCESS_FLAGS_NONE, &error);
    if (process) {
        g_object_unref(process);
    } else {
        std::cerr << "Cannot launch " << arguments.front() << ": " << error->message << '\n';
        g_error_free(error);
    }
}

void WaylandMenu::State::editCountryCode(Popup& popup, xkb_keysym_t symbol) {
    if (symbol == XKB_KEY_Escape) {
        popup.editing.reset();
        popup.countryCode.clear();
    } else if (symbol == XKB_KEY_BackSpace) {
        if (!popup.countryCode.empty()) popup.countryCode.pop_back();
    } else if (symbol == XKB_KEY_Return || symbol == XKB_KEY_KP_Enter) {
        if (popup.countryCode.size() == 2) {
            const auto& item = popup.items[*popup.editing];
            auto arguments = item.arguments;
            arguments.push_back(popup.countryCode);
            launch(std::move(arguments), item.keepParentOpen ? depthOf(popup) : 0);
        }
        return;
    } else if (popup.countryCode.size() < 2
        && ((symbol >= XKB_KEY_a && symbol <= XKB_KEY_z) || (symbol >= XKB_KEY_A && symbol <= XKB_KEY_Z))) {
        popup.countryCode.push_back(static_cast<char>(symbol >= XKB_KEY_a ? symbol - XKB_KEY_a + 'A' : symbol));
    } else {
        return;
    }
    render(popup);
}

void WaylandMenu::State::button(std::uint32_t serial, std::uint32_t button, bool pressed) {
    if (popups.empty()) {
        if (button != BTN_RIGHT || !pressed) return;
        const auto output = std::ranges::find_if(outputs, [&](const auto& output) { return output->surface == pointerSurface; });
        if (output != outputs.end()) openRoot(**output, serial);
        return;
    }
    if (const auto depth = popupUnderPointer()) {
        if (button == BTN_LEFT && !pressed) {
            if (const auto selected = itemUnderPointer(*popups[*depth])) select(*depth, *selected);
        }
    } else if (pressed) {
        closeFrom(0);
    }
}

void WaylandMenu::State::navigate(Popup& popup, int direction, bool boundary) {
    auto index = static_cast<int>(popup.items.size());
    if (popup.selected && !boundary) index = static_cast<int>(*popup.selected);
    else if (direction > 0) index = -1;
    do {
        index += direction;
        if (index < 0 || index >= static_cast<int>(popup.items.size())) return;
    } while (popup.items[index].kind == MenuItem::Kind::disabled);
    popup.selected = static_cast<std::size_t>(index);
    if (*popup.selected < popup.first) popup.first = *popup.selected;
    if (*popup.selected >= popup.first + popup.visibleRows()) popup.first = *popup.selected + 1 - popup.visibleRows();
    render(popup);
}

void WaylandMenu::State::key(xkb_keysym_t symbol) {
    if (popups.empty()) return;
    const auto depth = popups.size() - 1;
    auto& popup = *popups.back();
    if (popup.editing) {
        editCountryCode(popup, symbol);
        return;
    }
    switch (symbol) {
    case XKB_KEY_Escape: closeFrom(0); break;
    case XKB_KEY_Left: if (depth > 0) closeFrom(depth); break;
    case XKB_KEY_Down: navigate(popup, 1); break;
    case XKB_KEY_Up: navigate(popup, -1); break;
    case XKB_KEY_Home: navigate(popup, 1, true); break;
    case XKB_KEY_End: navigate(popup, -1, true); break;
    case XKB_KEY_Right:
        if (popup.selected && branches(popup.items[*popup.selected])) openChild(depth, *popup.selected);
        break;
    case XKB_KEY_Return:
    case XKB_KEY_KP_Enter:
    case XKB_KEY_space:
        if (!popup.selected) navigate(popup, 1);
        if (popup.selected) select(depth, *popup.selected);
        break;
    default: break;
    }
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
                    self.pointerSurface = nullptr;
                    self.cancelHover();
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
                if (const auto depth = self.popupUnderPointer()) {
                    self.wheel += wl_fixed_to_double(value);
                    if (std::abs(self.wheel) >= 8) {
                        self.scroll(*self.popups[*depth], self.wheel > 0 ? 1 : -1);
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
        closeFrom(0);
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
            .leave = [](void*, wl_keyboard*, std::uint32_t, wl_surface*) {},
            .key = [](void* data, wl_keyboard*, std::uint32_t, std::uint32_t, std::uint32_t key, std::uint32_t state) {
                auto& self = *static_cast<State*>(data);
                if (self.keys && state == WL_KEYBOARD_KEY_STATE_PRESSED) self.key(xkb_state_key_get_one_sym(self.keys, key + 8));
            },
            .modifiers = [](void* data, wl_keyboard*, std::uint32_t, std::uint32_t depressed, std::uint32_t latched,
                            std::uint32_t locked, std::uint32_t group) {
                if (auto* keys = static_cast<State*>(data)->keys) xkb_state_update_mask(keys, depressed, latched, locked, 0, 0, group);
            },
            .repeat_info = [](void*, wl_keyboard*, int, int) {},
        };
        wl_keyboard_add_listener(keyboard, &listener, this);
    } else if (!(capabilities & WL_SEAT_CAPABILITY_KEYBOARD) && keyboard) {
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
bool WaylandMenu::failed() const { return state->broken; }
