#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <vector>

struct MenuItem {
    enum class Kind { disabled, command, submenu, source, countryCode };

    std::string label;
    Kind kind = Kind::disabled;
    std::vector<std::string> arguments;
    std::vector<MenuItem> children;
};

struct Palette {
    std::uint32_t background = 0x242628;
    std::uint32_t foreground = 0xf5f5f5;
    std::uint32_t highlight = 0x44484c;
};

std::expected<std::vector<MenuItem>, std::string> readMenu(const std::filesystem::path& path);
std::expected<std::vector<MenuItem>, std::string> readSubmenu(const char* json);
std::expected<Palette, std::string> readPalette(const std::filesystem::path& path);
