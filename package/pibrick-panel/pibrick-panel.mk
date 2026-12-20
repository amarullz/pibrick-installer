################################################################################
#
# pibrick-panel
#
################################################################################

PIBRICK_PANEL_VERSION = local
PIBRICK_PANEL_SITE = $(BR2_EXTERNAL_PIBRICK_PATH)/package/pibrick-panel/src
PIBRICK_PANEL_SITE_METHOD = local

PIBRICK_PANEL_MODULE_SUBDIRS = .

$(eval $(kernel-module))
$(eval $(generic-package))
