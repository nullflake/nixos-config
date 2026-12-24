#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

struct MenuItem {
    enum class Kind { disabled, command, submenu, source, countryCode, adjust };

    std::string label;
    Kind kind = Kind::disabled;
    std::vector<std::string> arguments;
    std::vector<MenuItem> children;
    std::vector<std::string> statusSource;
    int statusInterval = 0;
    std::string statusKey;
    std::optional<std::pair<std::string, std::string>> visibleWhen;
    bool keepParentOpen = false;
    int step = 0;
    int minimum = 0;
    int maximum = 0;
};

using MenuStatus = std::unordered_map<std::string, std::string>;

struct Palette {
    std::uint32_t background = 0x242628;
    std::uint32_t foreground = 0xf5f5f5;
    std::uint32_t highlight = 0x44484c;
    std::uint32_t accent = 0x9dcfcf;
    std::uint32_t selectionBackground = 0xa6b7d4;
    std::uint32_t selectionForeground = 0x202a39;
};

std::expected<std::vector<MenuItem>, std::string> readMenu(const std::filesystem::path& path);
std::expected<std::vector<MenuItem>, std::string> readSubmenu(const char* json);
std::expected<MenuStatus, std::string> readMenuStatus(const char* json);
std::expected<Palette, std::string> readPalette(const std::filesystem::path& path);
