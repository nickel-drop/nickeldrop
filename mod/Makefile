# NickelDrop mod for Nickel. Build with build.sh (it runs this in the kobuild Qt6 SDK image).
NH_QT_MAJOR ?= 6
NICKELHOOK ?= NickelHook/
VERSION ?= 0.4.3
include $(patsubst %/,%,$(NICKELHOOK))/NickelHook.mk

override PKGCONF  += Qt$(NH_QT_MAJOR)Widgets
override LIBRARY  := src/libNickelDrop.so
override SOURCES  += src/nickeldrop.cc src/ui.cc
override CFLAGS   += -Wall -Wextra -fvisibility=hidden
override CXXFLAGS += -Wall -Wextra -Wno-missing-field-initializers -fvisibility=hidden -fvisibility-inlines-hidden
ifeq ($(NH_QT_MAJOR),5)
# Firmware 4.x: GCC 4.9's C++ library headers (the Qt 5 image wraps a newer compiler around them).
override CXXFLAGS += -std=gnu++11
endif
override CPPFLAGS += -DNICKELDROP_VERSION='"$(VERSION)"'

override SKIPCONFIGURE += strip
strip:
	$(STRIP) --strip-unneeded src/libNickelDrop.so
.PHONY: strip

include $(patsubst %/,%,$(NICKELHOOK))/NickelHook.mk
