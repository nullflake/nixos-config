#include "menuConfig.hpp"
#include "waylandMenu.hpp"

#include <cerrno>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>

#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <wayland-client.h>

namespace {
constexpr int readinessFd = 3;
constexpr int readinessTimeoutMs = 10000;

int reportError(const std::string& message, GError* error = nullptr) {
    std::cerr << message;
    if (error) {
        std::cerr << ": " << error->message;
        g_error_free(error);
    }
    std::cerr << '\n';
    return EXIT_FAILURE;
}

int restart(const std::filesystem::path& config) {
    std::error_code executableError;
    auto executable = std::filesystem::read_symlink("/proc/self/exe", executableError).string();
    if (executableError) {
        return reportError("Cannot resolve the context menu executable: " + executableError.message());
    }
    int channel[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, channel) < 0) {
        return reportError("Cannot create the restart readiness channel");
    }

    const auto path = config.string();
    const char* argv[] = {executable.c_str(), "--replace", "--report-ready", "--", path.c_str(), nullptr};
    GError* error = nullptr;
    const auto launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_SILENCE);
    g_subprocess_launcher_set_child_setup(launcher, +[](gpointer) { setsid(); }, nullptr, nullptr);
    g_subprocess_launcher_take_fd(launcher, channel[1], readinessFd);
    const std::unique_ptr<GSubprocess, decltype(&g_object_unref)> child(
        g_subprocess_launcher_spawnv(launcher, argv, &error), g_object_unref);
    g_object_unref(launcher);
    if (!child) {
        close(channel[0]);
        return reportError("Cannot restart the context menu", error);
    }

    pollfd ready{channel[0], POLLIN, 0};
    int result;
    do {
        result = poll(&ready, 1, readinessTimeoutMs);
    } while (result < 0 && errno == EINTR);
    char reply = 0;
    const bool acknowledged = result > 0 && read(channel[0], &reply, 1) == 1 && reply == 'R';
    close(channel[0]);
    if (!acknowledged) {
        if (result <= 0) g_subprocess_force_exit(child.get());
        return reportError(result == 0 ? "Context menu restart timed out" : "Replacement context menu did not become ready");
    }
    return EXIT_SUCCESS;
}
} // namespace

int main(int argc, char** argv) {
    gboolean check = false;
    gboolean restartMenu = false;
    gboolean replace = false;
    gboolean reportReady = false;
    gchar** files = nullptr;
    GOptionEntry options[] = {
        {"check-config", 0, 0, G_OPTION_ARG_NONE, &check, "Validate the TOML menu and exit", nullptr},
        {"restart", 0, 0, G_OPTION_ARG_NONE, &restartMenu, "Restart the menu on this display", nullptr},
        {"replace", 0, G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, &replace, nullptr, nullptr},
        {"report-ready", 0, G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, &reportReady, nullptr, nullptr},
        {G_OPTION_REMAINING, 0, 0, G_OPTION_ARG_FILENAME_ARRAY, &files, nullptr, "[CONFIG]"},
        {},
    };
    const std::unique_ptr<GOptionContext, decltype(&g_option_context_free)> optionsContext(
        g_option_context_new(nullptr), g_option_context_free);
    g_option_context_set_summary(optionsContext.get(), "Open a context menu on the Wayland desktop.");
    g_option_context_add_main_entries(optionsContext.get(), options, nullptr);
    GError* error = nullptr;
    if (!g_option_context_parse(optionsContext.get(), &argc, &argv, &error)) {
        return reportError("Invalid argument", error);
    }
    const std::unique_ptr<gchar*, decltype(&g_strfreev)> paths(files, g_strfreev);
    if ((files && files[0] && files[1]) || (restartMenu && replace) || (reportReady && !replace)) {
        return reportError("Use one menu file and one restart option");
    }

    const auto configDir = std::filesystem::path(g_get_user_config_dir()) / "contextMenu";
    const auto configPath = files && files[0] ? std::filesystem::path(files[0]) : configDir / "menu.toml";
    auto items = readMenu(configPath);
    if (!items) {
        return reportError("Invalid context menu configuration " + configPath.string() + ": " + items.error());
    }
    if (check) {
        return EXIT_SUCCESS;
    }
    if (restartMenu) {
        return restart(configPath);
    }

    const std::unique_ptr<wl_display, decltype(&wl_display_disconnect)> display(
        wl_display_connect(nullptr), wl_display_disconnect);
    if (!display) {
        return reportError("Context menu requires a Wayland display");
    }
    WaylandMenu menu(display.get(), std::move(*items), configDir / "colors.toml");
    if (!menu.prepare(reportReady)) {
        return EXIT_FAILURE;
    }

    const char* name = g_getenv("WAYLAND_DISPLAY");
    const std::unique_ptr<gchar, decltype(&g_free)> digest(
        g_compute_checksum_for_string(G_CHECKSUM_SHA256, name && *name ? name : "wayland-0", -1), g_free);
    const std::string applicationId = "local.ContextMenu.Display" + std::string(digest.get(), 16);
    const auto flags = static_cast<GApplicationFlags>(
        G_APPLICATION_ALLOW_REPLACEMENT | (replace ? G_APPLICATION_REPLACE : G_APPLICATION_DEFAULT_FLAGS));
    const std::unique_ptr<GApplication, decltype(&g_object_unref)> app(
        g_application_new(applicationId.c_str(), flags), g_object_unref);
    if (!g_application_register(app.get(), nullptr, &error)) {
        return reportError("Cannot register the context menu", error);
    }
    if (!g_application_get_dbus_connection(app.get())) {
        return reportError("Context menu requires a D-Bus session");
    }
    if (g_application_get_is_remote(app.get())) {
        return reportReady ? reportError("The replacement could not take ownership of the context menu") : EXIT_SUCCESS;
    }

    if (!menu.start(app.get())) {
        return EXIT_FAILURE;
    }
    g_application_hold(app.get());
    const auto notifyReady = +[](GApplication*, gpointer data) {
        auto& notify = *static_cast<gboolean*>(data);
        if (notify) {
            char reply = 'R';
            iovec payload{&reply, 1};
            msghdr message{};
            message.msg_iov = &payload;
            message.msg_iovlen = 1;
            sendmsg(readinessFd, &message, MSG_NOSIGNAL);
            close(readinessFd);
            notify = false;
        }
    };
    g_signal_connect(app.get(), "activate", G_CALLBACK(notifyReady), &reportReady);
    const int status = g_application_run(app.get(), 1, argv);
    return menu.failed() ? EXIT_FAILURE : status;
}
