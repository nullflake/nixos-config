"""Control a Yeelight color bulb over its local LAN protocol."""

import argparse
import json
import os
import re
import socket
import sys

PORT = 55443
TIMEOUT = 3
FADE = ["smooth", 400]
MIN_TEMP, MAX_TEMP = 1700, 6500
# Tuned for the bulb's LEDs, where blue looks stronger than on a screen.
COLORS = {
    "red": 0xFF0000,
    "orange": 0xFF6A00,
    "green": 0x00FF00,
    "blue": 0x0000FF,
    "purple": 0xC000FF,
    "pink": 0xFF2080,
}


class LampError(Exception):
    pass


class Lamp:
    def __init__(self, address):
        try:
            self.connection = socket.create_connection((address, PORT), TIMEOUT)
        except OSError as error:
            raise LampError(
                f"Could not reach the lamp at {address}: {error}"
            ) from error
        self.replies = self.connection.makefile("r", encoding="utf-8")
        self.lastId = 0

    def call(self, method, *params):
        self.lastId += 1
        request = {"id": self.lastId, "method": method, "params": params}
        try:
            self.connection.sendall(json.dumps(request).encode() + b"\r\n")
            # State notifications without an id can arrive before the reply.
            for line in self.replies:
                reply = json.loads(line)
                if reply.get("id") == self.lastId:
                    break
            else:
                raise LampError("The lamp closed the connection.")
        except (OSError, ValueError) as error:
            raise LampError(f"No valid reply from the lamp: {error}") from error
        if "error" in reply:
            message = reply["error"].get("message")
            if message == "client quota exceeded":
                raise LampError(
                    "The lamp got too many commands. Try again in a minute."
                )
            raise LampError(f"The lamp rejected {method}: {message}")
        return reply["result"]

    def state(self):
        names = ["power", "bright", "color_mode", "ct", "rgb"]
        return dict(zip(names, self.call("get_prop", *names), strict=True))

    def turnOn(self):
        """Turn on if needed and return the state read beforehand."""
        state = self.state()
        # The lamp rejects brightness and color changes while it is off.
        if state["power"] != "on":
            self.call("set_power", "on", *FADE)
        return state


def brightness(text):
    if not re.fullmatch(r"[+-]?\d{1,3}", text):
        raise argparse.ArgumentTypeError("use a percentage such as 40, +10 or -10")
    return text


def temperature(text):
    if re.fullmatch(r"[+-]\d{1,4}", text):
        return text
    if not re.fullmatch(r"\d{4}", text) or not MIN_TEMP <= int(text) <= MAX_TEMP:
        raise argparse.ArgumentTypeError(
            f"use a value from {MIN_TEMP} to {MAX_TEMP}, or a change such as +400"
        )
    return text


def color(text):
    if text.lower() in COLORS:
        return COLORS[text.lower()]
    if not re.fullmatch(r"#?[0-9a-fA-F]{6}", text) or int(text.lstrip("#"), 16) == 0:
        raise argparse.ArgumentTypeError(
            f"use {', '.join(COLORS)}, or a hex color other than black"
        )
    return int(text.lstrip("#"), 16)


def describe(state):
    if state["power"] != "on":
        return "Off"
    if state["color_mode"] == "2":
        tone = f"{state['ct']} K"
    else:
        tone = f"#{int(state['rgb']):06x}"
    return f"On, {state['bright']}%, {tone}"


def menuStatus(state):
    """Return the labels shown in the context menu."""
    if state["power"] != "on":
        return dict.fromkeys(["power", "brightness", "temperature"], "Off")
    return {
        "power": "On",
        "brightness": f"{state['bright']}%",
        # The lamp still reports its last white temperature while it shows a color.
        "temperature": f"{state['ct']} K" if state["color_mode"] == "2" else "Color",
    }


def adjusted(text, current, lowest, highest):
    """Apply an absolute value or a signed change within the lamp's range."""
    value = int(text)
    if text[0] in "+-":
        value += current
    return min(max(value, lowest), highest)


def parseArguments():
    parser = argparse.ArgumentParser(prog="lamp", description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("on", help="turn on")
    commands.add_parser("off", help="turn off")
    commands.add_parser("toggle", help="switch between on and off")
    commands.add_parser("status", help="show the current state").add_argument(
        "--json", action="store_true", help="print the context menu labels as JSON"
    )
    commands.add_parser("bright", help="set or adjust brightness").add_argument(
        "value", type=brightness, help="percentage such as 40, +10 or -10"
    )
    commands.add_parser("temp", help="set white temperature").add_argument(
        "value", type=temperature, help=f"{MIN_TEMP} to {MAX_TEMP} kelvin, +400 or -400"
    )
    commands.add_parser("color", help="set color").add_argument(
        "value", type=color, help=f"{', '.join(COLORS)}, or a hex color such as ff8800"
    )
    for name, rgb in COLORS.items():
        shortcut = commands.add_parser(name, help=f"same as color {name}")
        shortcut.set_defaults(command="color", value=rgb)
    return parser.parse_args()


def run(arguments):
    address = os.environ.get("LAMP_ADDRESS")
    if not address:
        raise LampError("LAMP_ADDRESS is not set.")
    lamp = Lamp(address)
    match arguments.command:
        case "on" | "off":
            lamp.call("set_power", arguments.command, *FADE)
        case "toggle":
            lamp.call("toggle")
        case "status":
            state = lamp.state()
            print(json.dumps(menuStatus(state)) if arguments.json else describe(state))
        case "bright":
            current = int(lamp.turnOn()["bright"])
            # The lamp's lowest level is 1%. Count it as 0 so steps stay round.
            base = 0 if current == 1 else current
            value = adjusted(arguments.value, base, 1, 100)
            if value != current:
                lamp.call("set_bright", value, *FADE)
        case "temp":
            state = lamp.turnOn()
            current = int(state["ct"])
            white = state["color_mode"] == "2"
            # From a color, a step first returns to the last white temperature.
            if not white and arguments.value[0] in "+-":
                value = current
            else:
                value = adjusted(arguments.value, current, MIN_TEMP, MAX_TEMP)
            if not white or value != current:
                lamp.call("set_ct_abx", value, *FADE)
        case "color":
            lamp.turnOn()
            lamp.call("set_rgb", arguments.value, *FADE)


def main():
    arguments = parseArguments()
    try:
        run(arguments)
    except LampError as error:
        sys.exit(str(error))


if __name__ == "__main__":
    main()
