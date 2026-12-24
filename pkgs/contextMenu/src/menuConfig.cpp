#include "menuConfig.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>

#include <nlohmann/json.hpp>
#include <toml++/toml.hpp>

namespace {
using Json = nlohmann::json;

struct ActionField {
    std::string_view name;
    MenuItem::Kind kind;
};

constexpr std::array actionFields{
    ActionField{"command", MenuItem::Kind::command},
    ActionField{"country_code", MenuItem::Kind::countryCode},
    ActionField{"adjust", MenuItem::Kind::adjust},
    ActionField{"submenu", MenuItem::Kind::submenu},
    ActionField{"source", MenuItem::Kind::source},
};

template<typename Contains>
const ActionField* findAction(Contains contains) {
    const ActionField* match = nullptr;
    for (const auto& action : actionFields) {
        if (!contains(action.name)) continue;
        if (match) throw std::runtime_error("Menu items can define only one action");
        match = &action;
    }
    return match;
}

std::string label(std::string value) {
    if (value.find('\0') != std::string::npos) {
        throw std::runtime_error("Menu labels cannot contain a NUL character");
    }
    return value;
}

void validateArguments(const std::vector<std::string>& args) {
    if (args.empty() || args.front().empty() || std::ranges::any_of(args, [](const auto& arg) {
            return arg.find('\0') != std::string::npos;
        })) {
        throw std::runtime_error("Menu commands need an executable and cannot contain NUL characters");
    }
}

std::vector<std::string> tomlArguments(const toml::array* values) {
    if (!values) throw std::runtime_error("Menu commands must be arrays of strings");
    std::vector<std::string> arguments;
    for (const auto& arg : *values) {
        const auto value = arg.value<std::string>();
        if (!value) throw std::runtime_error("Menu commands must be arrays of strings");
        arguments.push_back(*value);
    }
    validateArguments(arguments);
    return arguments;
}

std::vector<MenuItem> tomlItems(const toml::array* entries, bool hasStatusSource = false) {
    if (!entries) {
        throw std::runtime_error("Expected an array of menu items");
    }
    std::vector<MenuItem> items;
    for (const auto& entry : *entries) {
        const auto* fields = entry.as_table();
        const auto name = fields ? (*fields)["label"].value<std::string>() : std::nullopt;
        if (!name) {
            throw std::runtime_error("Each menu item needs a text label");
        }

        MenuItem item;
        item.label = label(*name);
        if (const auto status = (*fields)["status_key"]) {
            const auto key = status.value<std::string>();
            if (!hasStatusSource || !key || key->empty() || key->find('\0') != std::string::npos) {
                throw std::runtime_error("status_key requires a nonempty string and an enclosing status_source");
            }
            item.statusKey = *key;
        }
        if (const auto* action = findAction([&](auto key) { return fields->contains(key); })) {
            item.kind = action->kind;
            const auto values = (*fields)[action->name].as_array();
            if (item.kind != MenuItem::Kind::submenu) item.arguments = tomlArguments(values);
        }
        if (item.kind == MenuItem::Kind::adjust || fields->contains("step") || fields->contains("range")) {
            const auto step = (*fields)["step"].value_exact<std::int64_t>();
            const auto* range = (*fields)["range"].as_array();
            const auto minimum = range && range->size() == 2 ? range->get(0)->value_exact<std::int64_t>() : std::nullopt;
            const auto maximum = minimum ? range->get(1)->value_exact<std::int64_t>() : std::nullopt;
            if (item.kind != MenuItem::Kind::adjust || item.statusKey.empty() || !step || *step < 1 || *step > 10000
                || !maximum || *minimum < 0 || *minimum >= *maximum || *maximum > 99999) {
                throw std::runtime_error("adjust requires a status_key, a step from 1 to 10000, and an ascending range within 0 to 99999");
            }
            item.step = static_cast<int>(*step);
            item.minimum = static_cast<int>(*minimum);
            item.maximum = static_cast<int>(*maximum);
        }
        if (fields->contains("visible_when")) {
            const auto* condition = (*fields)["visible_when"].as_table();
            const auto key = condition ? (*condition)["key"].value<std::string>() : std::nullopt;
            const auto value = condition ? (*condition)["value"].value<std::string>() : std::nullopt;
            if (!hasStatusSource || item.kind != MenuItem::Kind::command || !key || key->empty()
                || key->find('\0') != std::string::npos || !value || value->empty()
                || value->find_first_of("\0\r\n", 0, 3) != std::string::npos) {
                throw std::runtime_error("visible_when requires a command, an enclosing status_source, and nonempty key and value strings");
            }
            item.visibleWhen.emplace(*key, *value);
        }
        if (const auto source = (*fields)["status_source"]) {
            if (item.kind != MenuItem::Kind::submenu) throw std::runtime_error("status_source requires a submenu");
            item.statusSource = tomlArguments(source.as_array());
        }
        if (const auto option = (*fields)["status_interval"]) {
            const auto seconds = option.value_exact<std::int64_t>();
            if (item.statusSource.empty() || !seconds || *seconds < 1 || *seconds > 3600) {
                throw std::runtime_error("status_interval requires a status_source and 1 to 3600 seconds");
            }
            item.statusInterval = static_cast<int>(*seconds);
        }
        if (item.kind == MenuItem::Kind::submenu) {
            item.children = tomlItems((*fields)["submenu"].as_array(), hasStatusSource || !item.statusSource.empty());
        }
        if (const auto option = (*fields)["keep_parent_open"]) {
            const auto enabled = option.value<bool>();
            if (!enabled || (item.kind != MenuItem::Kind::command && item.kind != MenuItem::Kind::countryCode)) {
                throw std::runtime_error("keep_parent_open requires a boolean and a command or country_code action");
            }
            item.keepParentOpen = *enabled;
        }
        items.push_back(std::move(item));
    }
    return items;
}

std::vector<MenuItem> jsonItems(const Json& entries) {
    if (!entries.is_array()) {
        throw std::runtime_error("Expected an array of menu items");
    }
    std::vector<MenuItem> items;
    for (const auto& entry : entries) {
        MenuItem item;
        item.label = label(entry.at("label").get<std::string>());
        if (const auto* action = findAction([&](auto key) { return entry.contains(key); })) {
            item.kind = action->kind;
            if (item.kind == MenuItem::Kind::adjust) throw std::runtime_error("Menu sources cannot contain adjust items");
            const auto& values = entry.at(action->name);
            if (item.kind == MenuItem::Kind::submenu) {
                item.children = jsonItems(values);
            } else {
                item.arguments = values.get<std::vector<std::string>>();
                validateArguments(item.arguments);
            }
        }
        items.push_back(std::move(item));
    }
    return items;
}

std::uint32_t color(const toml::table& values, const char* key) {
    const auto value = values[key].value<std::string>();
    std::uint32_t rgb;
    if (value && value->size() == 7 && value->front() == '#') {
        const auto end = value->data() + value->size();
        const auto parsed = std::from_chars(value->data() + 1, end, rgb, 16);
        if (parsed.ec == std::errc{} && parsed.ptr == end) {
            return rgb;
        }
    }
    throw std::runtime_error(std::string("Expected a #RRGGBB color for ") + key);
}
} // namespace

std::expected<std::vector<MenuItem>, std::string> readMenu(const std::filesystem::path& path) {
    try {
        return tomlItems(toml::parse_file(path.string())["items"].as_array());
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::expected<std::vector<MenuItem>, std::string> readSubmenu(const char* json) {
    try {
        return jsonItems(Json::parse(json));
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::expected<MenuStatus, std::string> readMenuStatus(const char* json) {
    try {
        auto values = Json::parse(json).get<MenuStatus>();
        for (const auto& [key, value] : values) {
            if (value.empty() || value.find_first_of("\0\r\n", 0, 3) != std::string::npos) {
                throw std::runtime_error("Menu status values must be nonempty single-line strings");
            }
        }
        return values;
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::expected<Palette, std::string> readPalette(const std::filesystem::path& path) {
    try {
        const auto values = toml::parse_file(path.string());
        Palette palette{color(values, "background"), color(values, "foreground"), color(values, "highlight")};
        if (values.contains("accent")) palette.accent = color(values, "accent");
        if (values.contains("selection_background")) palette.selectionBackground = color(values, "selection_background");
        if (values.contains("selection_foreground")) palette.selectionForeground = color(values, "selection_foreground");
        return palette;
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}
