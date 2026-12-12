#---------------------------------------------------------------------------------
# Builds lumi-switch2-fix.nro.
#
# By default it's a native Switch 2 app, built with kaiHEN's Switch 2 devkit
# (libounce, from https://github.com/ouncebrew/ounce-devkit) on top of devkitPro.
# kaiHEN's loader warns about apps built for the Switch 1 or with an older devkit.
#
#   make             -> lumi-switch2-fix.nro for Switch 2 (needs libounce)
#   make SWITCH1=1   -> a Switch 1 build with plain libnx
#   make clean       (run it when switching between the two)
#
# Based on the standard libnx application template. To build the PC test
# version instead, see host/Makefile.
#---------------------------------------------------------------------------------
.SUFFIXES:

ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment. export DEVKITPRO=<path to>/devkitpro")
endif

TOPDIR ?= $(CURDIR)
ifeq ($(SWITCH1),1)
include $(DEVKITPRO)/libnx/switch_rules
CPU_FLAGS := -march=armv8-a+crc+crypto -mtune=cortex-a57
else
ifeq ($(wildcard $(DEVKITPRO)/libounce/switch2_rules),)
$(error "kaiHEN's Switch 2 devkit (libounce) is not installed. See the README, or build for Switch 1 with: make SWITCH1=1")
endif
include $(DEVKITPRO)/libounce/switch2_rules
CPU_FLAGS := $(SWITCH2_CPU)
endif

#---------------------------------------------------------------------------------
TARGET      := lumi-switch2-fix
BUILD       := build
SOURCES     := source lz4
DATA        :=
INCLUDES    := source lz4
ICON        := icon.jpg

APP_TITLE   := Lumi Switch 2 Fix
APP_AUTHOR  := lumi-switch2-fix contributors
APP_VERSION := 1.1.0-beta

#---------------------------------------------------------------------------------
ARCH    := $(CPU_FLAGS) -mtp=soft -fPIE

CFLAGS  := -g -Wall -Wno-format-truncation -O2 -ffunction-sections $(ARCH) $(DEFINES)
CFLAGS  += $(INCLUDE) -D__SWITCH__

CXXFLAGS := $(CFLAGS) -fno-rtti -fno-exceptions

ASFLAGS := -g $(ARCH)
LDFLAGS  = -specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,-Map,$(notdir $*.map)

LIBS    := -lnx
LIBDIRS := $(PORTLIBS) $(LIBNX)

#---------------------------------------------------------------------------------
ifneq ($(BUILD),$(notdir $(CURDIR)))
#---------------------------------------------------------------------------------

export OUTPUT  := $(CURDIR)/$(TARGET)
export TOPDIR  := $(CURDIR)

export VPATH   := $(foreach dir,$(SOURCES),$(CURDIR)/$(dir)) \
                  $(foreach dir,$(DATA),$(CURDIR)/$(dir))

export DEPSDIR := $(CURDIR)/$(BUILD)

CFILES   := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
CPPFILES := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
SFILES   := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))
BINFILES := $(foreach dir,$(DATA),$(notdir $(wildcard $(dir)/*.*)))

ifeq ($(strip $(CPPFILES)),)
	export LD := $(CC)
else
	export LD := $(CXX)
endif

export OFILES_BIN := $(addsuffix .o,$(BINFILES))
export OFILES_SRC := $(CPPFILES:.cpp=.o) $(CFILES:.c=.o) $(SFILES:.s=.o)
export OFILES     := $(OFILES_BIN) $(OFILES_SRC)
export HFILES_BIN := $(addsuffix .h,$(subst .,_,$(BINFILES)))

export INCLUDE := $(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
                  $(foreach dir,$(LIBDIRS),-I$(dir)/include) \
                  -I$(CURDIR)/$(BUILD)

export LIBPATHS := $(foreach dir,$(LIBDIRS),-L$(dir)/lib)

export APP_ICON := $(TOPDIR)/$(ICON)
export NROFLAGS += --icon=$(APP_ICON) --nacp=$(CURDIR)/$(TARGET).nacp

.PHONY: $(BUILD) clean all

all: $(BUILD)

$(BUILD):
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

clean:
	@echo clean ...
	@rm -fr $(BUILD) $(TARGET).nro $(TARGET).nacp $(TARGET).elf

#---------------------------------------------------------------------------------
else
.PHONY: all

DEPENDS := $(OFILES:.o=.d)

all: $(OUTPUT).nro

$(OUTPUT).nro: $(OUTPUT).elf $(OUTPUT).nacp

$(OUTPUT).elf: $(OFILES)

$(OFILES_SRC): $(HFILES_BIN)

-include $(DEPENDS)

#---------------------------------------------------------------------------------
endif
#---------------------------------------------------------------------------------
