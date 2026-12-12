import argparse
import json
import subprocess
import sys
import tomllib
from hashlib import sha256
from importlib import import_module
from pathlib import Path
from threading import Thread

import gi

gi.require_version("Gdk", "3.0")
gi.require_version("Gtk", "3.0")
gi.require_version("GtkLayerShell", "0.1")

Gdk = import_module("gi.repository.Gdk")
Gio = import_module("gi.repository.Gio")
GLib = import_module("gi.repository.GLib")
Gdk.set_allowed_backends("wayland")
Gtk = import_module("gi.repository.Gtk")
GtkLayerShell = import_module("gi.repository.GtkLayerShell")


def launch(_item, command):
    try:
        Gio.Subprocess.new(command, Gio.SubprocessFlags.NONE)
    except GLib.Error as error:
        print(f"Cannot launch {command[0]}: {error.message}", file=sys.stderr)


def open_menu(_window, event, menu):
    if event.button != Gdk.BUTTON_SECONDARY:
        return False

    menu.popup_at_pointer(event)
    return True


def set_menu_layer(_menu, window, layer):
    GtkLayerShell.set_layer(window, layer)


def validate_items(items):
    if not isinstance(items, list):
        raise TypeError("Expected an array of menu items")
    for item in items:
        if not isinstance(item, dict) or not isinstance(item.get("label"), str):
            raise TypeError("Each menu item needs a text label")
        if "\0" in item["label"]:
            raise ValueError("Menu labels cannot contain a NUL character")

        if "source" in item:
            command = item["source"]
        elif "submenu" in item:
            validate_items(item["submenu"])
            continue
        elif "command" in item:
            command = item["command"]
        else:
            continue

        if not isinstance(command, list) or any(not isinstance(arg, str) for arg in command):
            raise TypeError("Menu commands must be arrays of strings")
        if not command or not command[0] or any("\0" in arg for arg in command):
            raise ValueError("Menu commands need an executable and cannot contain NUL characters")
    return items


def refresh_submenu(menu, command):
    if getattr(menu, "_refresh_pending", False):
        return
    menu._refresh_pending = True

    def apply_result(items):
        menu._refresh_pending = False
        if items == getattr(menu, "_source_items", None):
            return
        menu._source_items = items
        for child in menu.get_children():
            child.destroy()
        append_items(menu, items)

    def load():
        try:
            result = subprocess.run(command, stdout=subprocess.PIPE, check=True, timeout=0.75)
            items = validate_items(json.loads(result.stdout))
        except (OSError, subprocess.SubprocessError, TypeError, ValueError) as error:
            print(f"Cannot load submenu from {command[0]}: {error}", file=sys.stderr)
            items = [{"label": "Menu items unavailable"}]
        GLib.idle_add(apply_result, items or [{"label": "No items"}])

    Thread(target=load, daemon=True).start()


def append_items(menu, items):
    for item in items:
        entry = Gtk.MenuItem.new_with_label(item["label"])
        if "source" in item:
            submenu = build_menu([{"label": "Loading…"}])
            submenu.connect("show", refresh_submenu, item["source"])
            entry.set_submenu(submenu)
        elif "submenu" in item:
            entry.set_submenu(build_menu(item["submenu"]))
        elif "command" in item:
            entry.connect("activate", launch, item["command"])
        else:
            entry.set_sensitive(False)
        menu.append(entry)
        entry.show()


def build_menu(items):
    menu = Gtk.Menu()
    menu.get_style_context().add_class("context-menu")
    append_items(menu, items)
    return menu


def desktop_surface(monitor, items, refresh_menu_style):
    window = Gtk.Window()
    window.set_decorated(False)
    window.set_visual(window.get_screen().get_rgba_visual())

    css = Gtk.CssProvider()
    css.load_from_data(b"window { background-color: transparent; }")
    window.get_style_context().add_provider(css, Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION)

    GtkLayerShell.init_for_window(window)
    GtkLayerShell.set_namespace(window, "context-menu")
    GtkLayerShell.set_monitor(window, monitor)
    GtkLayerShell.set_layer(window, GtkLayerShell.Layer.BOTTOM)
    GtkLayerShell.set_keyboard_mode(window, GtkLayerShell.KeyboardMode.NONE)
    GtkLayerShell.set_exclusive_zone(window, -1)
    for edge in (
        GtkLayerShell.Edge.TOP,
        GtkLayerShell.Edge.BOTTOM,
        GtkLayerShell.Edge.LEFT,
        GtkLayerShell.Edge.RIGHT,
    ):
        GtkLayerShell.set_anchor(window, edge, True)

    menu = build_menu(items)
    menu.attach_to_widget(window, None)
    menu.connect("show", refresh_menu_style)
    # Keep the popup above the panel while the menu is open.
    menu.connect("map", set_menu_layer, window, GtkLayerShell.Layer.OVERLAY)
    menu.connect("unmap", set_menu_layer, window, GtkLayerShell.Layer.BOTTOM)
    window.add_events(Gdk.EventMask.BUTTON_PRESS_MASK)
    window.connect("button-press-event", open_menu, menu)
    window.show()
    return window


def menu_style_loader(screen, css_path):
    menu_css = None
    loaded_css = b""

    def refresh_menu_style(_menu):
        nonlocal loaded_css, menu_css
        try:
            css = css_path.read_bytes()
        except FileNotFoundError:
            css = b""
        except OSError as error:
            print(f"Cannot read desktop menu theme: {error}", file=sys.stderr)
            return

        if css == loaded_css:
            return

        replacement = None
        if css:
            replacement = Gtk.CssProvider()
            try:
                replacement.load_from_data(css)
            except GLib.Error as error:
                print(f"Cannot load desktop menu theme: {error.message}", file=sys.stderr)
                return
            Gtk.StyleContext.add_provider_for_screen(
                screen, replacement, Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION
            )
        if menu_css is not None:
            Gtk.StyleContext.remove_provider_for_screen(screen, menu_css)
        menu_css = replacement
        loaded_css = css

    return refresh_menu_style


def run_menu(display, config_dir, items):
    refresh_menu_style = menu_style_loader(display.get_default_screen(), config_dir / "noctalia.css")
    surfaces = {}

    def add_monitor(_display, monitor):
        surfaces[monitor] = desktop_surface(monitor, items, refresh_menu_style)

    def remove_monitor(_display, monitor):
        surfaces.pop(monitor).destroy()

    display.connect("monitor-added", add_monitor)
    display.connect("monitor-removed", remove_monitor)
    for index in range(display.get_n_monitors()):
        add_monitor(display, display.get_monitor(index))


def main():
    parser = argparse.ArgumentParser(description="Open a context menu on the Wayland desktop.")
    parser.add_argument("--check-config", action="store_true", help="Validate the TOML menu and exit.")
    parser.add_argument("--restart", action="store_true", help="Restart the menu on this display.")
    parser.add_argument("--replace", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("config", nargs="?", type=Path, help="Use an alternate TOML menu file.")
    args = parser.parse_args()

    config_dir = Path(GLib.get_user_config_dir()) / "contextMenu"
    config_file = args.config or config_dir / "menu.toml"
    try:
        with config_file.open("rb") as file:
            items = validate_items(tomllib.load(file)["items"])
    except (OSError, KeyError, TypeError, ValueError) as error:
        sys.exit(f"Invalid context menu configuration {config_file}: {error}")
    if args.check_config:
        return 0

    if not Gtk.init_check(sys.argv)[0] or not GtkLayerShell.is_supported():
        sys.exit("Desktop menu requires Wayland with layer-shell support")

    display = Gdk.Display.get_default()
    if args.restart:
        try:
            Gio.bus_get_sync(Gio.BusType.SESSION, None)
            subprocess.Popen(
                [sys.executable, sys.argv[0], "--replace", str(config_file)],
                stdin=subprocess.DEVNULL,
                start_new_session=True,
            )
        except (GLib.Error, OSError) as error:
            sys.exit(f"Cannot restart the context menu: {error}")
        return 0

    display_id = sha256(display.get_name().encode()).hexdigest()[:16]
    flags = Gio.ApplicationFlags.ALLOW_REPLACEMENT
    if args.replace:
        flags |= Gio.ApplicationFlags.REPLACE
    application = Gio.Application(application_id=f"local.ContextMenu.Display{display_id}", flags=flags)
    try:
        application.register(None)
    except GLib.Error as error:
        sys.exit(f"Cannot register the context menu: {error.message}")
    if application.get_dbus_connection() is None:
        sys.exit("Context menu requires a D-Bus session")
    if application.get_is_remote():
        return 0

    def activate(app):
        app.hold()
        run_menu(display, config_dir, items)

    application.connect("activate", activate)
    return application.run([sys.argv[0]])


if __name__ == "__main__":
    sys.exit(main())
