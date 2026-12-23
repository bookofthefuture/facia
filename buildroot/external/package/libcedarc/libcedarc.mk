################################################################################
#
# libcedarc: mpp_libcedarc from the TinyVision Tina SDK (V851s/V853 = sun8iw21)
#
################################################################################

LIBCEDARC_VERSION = tina-2.8
LIBCEDARC_SITE = $(BR2_EXTERNAL_FACIA_PATH)/../../tools/third_party/TinyVision/tina/openwrt/package/allwinner/multimedia/tina_multimedia/mpp_libcedarc
LIBCEDARC_SITE_METHOD = local
LIBCEDARC_LICENSE = Allwinner (framework source and prebuilt codec libraries)
LIBCEDARC_INSTALL_STAGING = YES
LIBCEDARC_AUTORECONF = YES
LIBCEDARC_DEPENDENCIES = zlib

LIBCEDARC_PREBUILT = $(@D)/library/toolchain-sunxi-arm-glibc

# Our kernel: 4.9 with ION on the sunxi IOMMU, as Tina selects for this chip.
LIBCEDARC_DEFS = -D__ENABLE_ZLIB__ -DCONF_KERNEL_VERSION_4_9 -DCONF_KERNEL_IOMMU
LIBCEDARC_LIBS = -L$(LIBCEDARC_PREBUILT) -ldl -lpthread
LIBCEDARC_CONF_ENV = \
	CFLAGS="$(TARGET_CFLAGS) $(LIBCEDARC_DEFS)" \
	CPPFLAGS="$(TARGET_CPPFLAGS) $(LIBCEDARC_DEFS)" \
	LDFLAGS="$(TARGET_LDFLAGS) $(LIBCEDARC_LIBS)"

# The SDK builds with -O0 -Werror; GCC 14 warns where the SDK's GCC 6 didn't.
define LIBCEDARC_FIX_FLAGS
	find $(@D) -name Makefile.inc -o -name Makefile.am | \
		xargs $(SED) 's/-Werror//g; s/-O0/-O2/g; s/-Wno-formati/-Wno-format/g'
	$(SED) 's/-Werror//g' $(@D)/configure.ac
	# Buildroot doesn't patch local-source packages: apply ours here.
	for p in $(LIBCEDARC_PKGDIR)/*.patch; do \
		patch -d $(@D) -p1 --forward < $$p || exit 1; \
	done
endef
LIBCEDARC_POST_RSYNC_HOOKS += LIBCEDARC_FIX_FLAGS

define LIBCEDARC_INSTALL_STAGING_EXTRA
	for f in $(LIBCEDARC_PREBUILT)/*.so; do \
		$(INSTALL) -D -m 0755 $$f $(STAGING_DIR)/usr/lib/$$(basename $$f); \
	done
	mkdir -p $(STAGING_DIR)/usr/include/cedarc
	cp -a $(@D)/include/*.h $(@D)/base/include/*.h $(STAGING_DIR)/usr/include/cedarc/
	cp -a $(@D)/vdecoder/include/*.h $(@D)/vdecoder/videoengine.h $(STAGING_DIR)/usr/include/cedarc/
endef
LIBCEDARC_POST_INSTALL_STAGING_HOOKS += LIBCEDARC_INSTALL_STAGING_EXTRA

define LIBCEDARC_INSTALL_TARGET_EXTRA
	for f in $(LIBCEDARC_PREBUILT)/*.so; do \
		$(INSTALL) -D -m 0755 $$f $(TARGET_DIR)/usr/lib/$$(basename $$f); \
	done
endef
LIBCEDARC_POST_INSTALL_TARGET_HOOKS += LIBCEDARC_INSTALL_TARGET_EXTRA

$(eval $(autotools-package))
