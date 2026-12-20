################################################################################
#
# pibrick-installer-tui
#
################################################################################

PIBRICK_INSTALLER_TUI_VERSION = 1.0
PIBRICK_INSTALLER_TUI_SITE = $(BR2_EXTERNAL_PIBRICK_PATH)/package/pibrick-installer-tui/src
PIBRICK_INSTALLER_TUI_SITE_METHOD = local

define PIBRICK_INSTALLER_TUI_BUILD_CMDS
	$(TARGET_CC) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) \
		-std=c11 -O2 -Wall -Wextra \
		-o $(@D)/pibrick-installer-tui \
		$(@D)/installer_tui.c
endef

define PIBRICK_INSTALLER_TUI_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 \
		$(@D)/pibrick-installer-tui \
		$(TARGET_DIR)/usr/bin/pibrick-installer-tui
endef

$(eval $(generic-package))
