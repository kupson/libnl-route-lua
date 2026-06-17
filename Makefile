#
# libnl-route Lua bindings for OpenWrt
#

include $(TOPDIR)/rules.mk

PKG_NAME:=libnl-route-lua
PKG_VERSION:=0.1.0
PKG_RELEASE:=4

PKG_LICENSE:=LGPL-2.1-or-later
PKG_MAINTAINER:=Rafal Kupka <r.kupson@gmail.com>
PKG_BUILD_PARALLEL:=1

include $(INCLUDE_DIR)/package.mk

define Package/libnl-route-lua
  SUBMENU:=Lua
  SECTION:=lang
  CATEGORY:=Languages
  TITLE:=Lua bindings for selected libnl-route operations
  URL:=https://github.com/thom311/libnl
  DEPENDS:=+lua +libnl-route
endef

define Package/libnl-route-lua/description
  Lua 5.1/LuaJIT-compatible bindings for selected libnl-route operations:
  IP address add/delete, bridge creation, link up/down, bridge enslaving,
  GRE/GRETAP creation, link deletion, and interface index lookup.
endef

define Build/Prepare
	rm -rf $(PKG_BUILD_DIR)
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src/* $(PKG_BUILD_DIR)/
	$(CP) ./LICENSE $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(MAKE) -C $(PKG_BUILD_DIR) \
		CC="$(TARGET_CC)" \
		CPPFLAGS="$(TARGET_CPPFLAGS) -D_GNU_SOURCE -I$(STAGING_DIR)/usr/include -I$(STAGING_DIR)/usr/include/libnl3" \
		CFLAGS="$(TARGET_CFLAGS) $(FPIC) -std=gnu99 -Wall -Wextra" \
		LDFLAGS="$(TARGET_LDFLAGS)" \
		LDLIBS="-lnl-route-3 -lnl-3"
endef

define Package/libnl-route-lua/install
	$(INSTALL_DIR) $(1)/usr/lib/lua
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/rtnl.so $(1)/usr/lib/lua/
endef

$(eval $(call BuildPackage,libnl-route-lua))
