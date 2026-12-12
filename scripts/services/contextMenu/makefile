PKG_CONFIG ?= pkg-config
WAYLAND_SCANNER ?= wayland-scanner
WAYLAND_PROTOCOLS ?= $(shell $(PKG_CONFIG) --variable=pkgdatadir wayland-protocols)
LAYER_SHELL_XML ?= $(shell $(PKG_CONFIG) --variable=pkgdatadir wlr-protocols)/unstable/wlr-layer-shell-unstable-v1.xml
BUILD_DIR ?= build
PACKAGES = wayland-client pangocairo gio-unix-2.0 xkbcommon tomlplusplus nlohmann_json
CXX_STANDARD = -std=c++23
PACKAGE_CFLAGS = $(shell $(PKG_CONFIG) --cflags $(PACKAGES))

CPPFLAGS += -I$(BUILD_DIR) $(PACKAGE_CFLAGS)
CXXFLAGS ?= -O2 -Wall -Wextra -Wpedantic
LDLIBS += $(shell $(PKG_CONFIG) --libs $(PACKAGES))

protocols = xdgShell layerShell viewporter fractionalScale cursorShape tablet
objects = $(addprefix $(BUILD_DIR)/,contextMenu.o menuConfig.o waylandMenu.o $(addsuffix .o,$(protocols)))
headers = $(addprefix $(BUILD_DIR)/,$(addsuffix .h,$(protocols)))

.PHONY: all clangdFlags
all: $(BUILD_DIR)/context-menu

# clangd runs outside the Nix compiler wrapper's build environment.
clangdFlags: $(headers)
	LC_ALL=C $(CXX) $(CXX_STANDARD) -E -x c++ - -v </dev/null >/dev/null 2>$(BUILD_DIR)/compilerIncludes
	{ printf '%s\n' -xc++ $(CXX_STANDARD) "-I$(abspath $(BUILD_DIR))" $(PACKAGE_CFLAGS); \
	  awk '/^#include <\.\.\.>/ { paths=1; next } /^End of search list/ { paths=0 } \
	       paths && /^ +\// { sub(/^ +/, ""); print "-isystem"; print }' $(BUILD_DIR)/compilerIncludes; \
	} >$(BUILD_DIR)/compile_flags.txt.tmp
	mv $(BUILD_DIR)/compile_flags.txt.tmp $(BUILD_DIR)/compile_flags.txt

$(BUILD_DIR)/context-menu: $(objects)
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

$(BUILD_DIR):
	mkdir -p $@

$(BUILD_DIR)/waylandMenu.o: $(headers)
$(BUILD_DIR)/%.o: %.cpp | $(BUILD_DIR)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(CXX_STANDARD) -MMD -MP -c $< -o $@

define protocol
$(BUILD_DIR)/$(1).h: $(2) makefile | $(BUILD_DIR)
	$$(WAYLAND_SCANNER) client-header $$< $$@
	sed -i 's/const char \*namespace\>/const char *namespace_/; s/, namespace);/, namespace_);/' $$@
$(BUILD_DIR)/$(1).c: $(2) | $(BUILD_DIR)
	$$(WAYLAND_SCANNER) private-code $$< $$@
$(BUILD_DIR)/$(1).o: $(BUILD_DIR)/$(1).c
	$$(CC) $$(CPPFLAGS) $$(CFLAGS) -c $$< -o $$@
endef
$(eval $(call protocol,xdgShell,$(WAYLAND_PROTOCOLS)/stable/xdg-shell/xdg-shell.xml))
$(eval $(call protocol,layerShell,$(LAYER_SHELL_XML)))
$(eval $(call protocol,viewporter,$(WAYLAND_PROTOCOLS)/stable/viewporter/viewporter.xml))
$(eval $(call protocol,fractionalScale,$(WAYLAND_PROTOCOLS)/staging/fractional-scale/fractional-scale-v1.xml))
$(eval $(call protocol,cursorShape,$(WAYLAND_PROTOCOLS)/staging/cursor-shape/cursor-shape-v1.xml))
$(eval $(call protocol,tablet,$(WAYLAND_PROTOCOLS)/stable/tablet/tablet-v2.xml))

-include $(objects:.o=.d)
