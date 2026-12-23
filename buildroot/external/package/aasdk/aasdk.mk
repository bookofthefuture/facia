################################################################################
#
# aasdk: Android Auto protocol library (opencardev fork, branch newdev)
#
################################################################################

AASDK_VERSION = 9bf6adf933665dee26532201719fac14a047ccf1
AASDK_SITE = $(call github,opencardev,aasdk,$(AASDK_VERSION))
AASDK_LICENSE = GPL-3.0+
AASDK_INSTALL_STAGING = YES
AASDK_DEPENDENCIES = boost protobuf host-protobuf libusb openssl
AASDK_SUPPORTS_IN_SOURCE_BUILD = NO

AASDK_CONF_OPTS = \
	-DSKIP_BUILD_PROTOBUF=ON \
	-DSKIP_BUILD_ABSL=ON \
	-DAASDK_TEST=OFF \
	-DAASDK_BENCHMARK=OFF \
	-DAASDK_CODE_COVERAGE=OFF \
	-DPROTOBUF_PROTOC_EXECUTABLE=$(HOST_DIR)/bin/protoc

# Upstream embeds a head-unit certificate and private key in Cryptor.cpp and ships them
# in cert/. Neither goes into our build: the hook deletes cert/ and replaces the embedded
# strings with a run-time read of one PEM file (certificate + key), supplied separately.
define AASDK_STRIP_EMBEDDED_CREDENTIAL
	rm -rf $(@D)/cert
	python3 $(AASDK_PKGDIR)/strip_credential.py $(@D)/src/Messenger/Cryptor.cpp $(@D)/CMakeLists.txt
endef
AASDK_POST_PATCH_HOOKS += AASDK_STRIP_EMBEDDED_CREDENTIAL

$(eval $(cmake-package))
