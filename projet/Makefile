.SUFFIXES:
ifeq ($(strip $(DEVKITPRO)),)
$(error Set DEVKITPRO to your devkitPro directory)
endif
TOPDIR ?= $(CURDIR)
include $(DEVKITPRO)/libnx/switch_rules
TARGET := gambonanza
APP_TITLE := Gambonanza NX
APP_AUTHOR := lucarchives
APP_VERSION := 1.1.6
BUILD := build
SOURCES := source
INCLUDES := source
ARCH := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
CFLAGS := -g -Wall -Wextra -Werror -O2 -ffunction-sections $(ARCH)
CFLAGS += $(INCLUDE) -D__SWITCH__
LDFLAGS = -specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,-Map,$(notdir $*.map)
LIBS := -Wl,--start-group -lminizip -lEGL -lglapi -ldrm_nouveau -lstdc++ -lz -lm -lnx -Wl,--end-group
LIBDIRS := $(TOPDIR)/vendor/switch $(LIBNX) $(DEVKITPRO)/portlibs/switch
ifneq ($(BUILD),$(notdir $(CURDIR)))
export OUTPUT := $(CURDIR)/$(TARGET)
export TOPDIR := $(CURDIR)
export VPATH := $(foreach dir,$(SOURCES),$(CURDIR)/$(dir))
export DEPSDIR := $(CURDIR)/$(BUILD)
CFILES := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
export LD := $(CC)
export OFILES := $(CFILES:.c=.o)
export INCLUDE := -I$(DEVKITPRO)/portlibs/switch/include/minizip  $(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) $(foreach dir,$(LIBDIRS),-I$(dir)/include)
export LIBPATHS := $(foreach dir,$(LIBDIRS),-L$(dir)/lib)
# icon.jpg (256 x 256) n'est pas publié : à défaut, l'icône par défaut de libnx est utilisée.
export APP_ICON := $(if $(wildcard $(CURDIR)/icon.jpg),$(CURDIR)/icon.jpg,$(LIBNX)/default_icon.jpg)
export NROFLAGS := --nacp=$(CURDIR)/$(TARGET).nacp --icon=$(APP_ICON)
.PHONY: all $(BUILD)
all: $(BUILD)
$(BUILD):
	@mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile
else
DEPENDS := $(OFILES:.o=.d)
.PHONY: all
all: $(OUTPUT).nro
$(OUTPUT).nro: $(OUTPUT).elf $(OUTPUT).nacp $(APP_ICON)
$(OUTPUT).nacp: $(TOPDIR)/Makefile
$(OUTPUT).elf: $(OFILES)
-include $(DEPENDS)
endif
