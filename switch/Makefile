#---------------------------------------------------------------------------------
# PSBox Nintendo Switch homebrew prototype (.nro) via devkitA64 + libnx
#---------------------------------------------------------------------------------
.SUFFIXES:

ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment.")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITPRO)/libnx/switch_rules

TARGET      := psbox_switch
BUILD       := ../build-switch/obj
OUTPUT_DIR  := ../build-switch
SOURCES     := source ../build-switch/generated
INCLUDES    := ../src ../extern/stb $(LIBNX)/include
ROMFS       := ../build-switch/romfs

APP_TITLE   := PSBox
APP_AUTHOR  := RafaelNGP
APP_VERSION := 2.0.0-proto
ICON        := icon.jpg

ARCH        := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE

CFLAGS      := -g -Wall -O2 -ffunction-sections $(ARCH) \
               -D__SWITCH__ -DXC_SWITCH_PROTOTYPE=1 \
               $(foreach dir,$(INCLUDES),-I$(dir))

CXXFLAGS    := $(CFLAGS) -fno-rtti -std=c++20

LDFLAGS     := -specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -L$(LIBNX)/lib -Wl,-Map,$(BUILD)/$(TARGET).map
LIBS        := -lnx -lm

SHARED_CPP  := ../src/ui/canvas.cpp \
               ../src/ui/font.cpp \
               ../src/ui/pad_icons.cpp \
               ../src/ui/strings.cpp

GEN_CPP     := $(wildcard ../build-switch/generated/*.cpp)
SRC_CPP     := source/main.cpp source/switch_shims.cpp $(SHARED_CPP) $(GEN_CPP)

OFILES      := $(patsubst %.cpp,$(BUILD)/%.o,$(subst ../,up_,$(SRC_CPP)))

.PHONY: all clean

all: $(OUTPUT_DIR)/$(TARGET).nro

$(OUTPUT_DIR)/$(TARGET).nacp:
	@mkdir -p $(OUTPUT_DIR)
	nacptool --create "$(APP_TITLE)" "$(APP_AUTHOR)" "$(APP_VERSION)" $@

$(BUILD)/%.o:
	@mkdir -p $(dir $@)
	$(eval REAL_SRC := $(subst up_,../,$(patsubst $(BUILD)/%.o,%.cpp,$@)))
	@echo "[CXX] $(REAL_SRC)"
	@$(CXX) -MMD -MP $(CXXFLAGS) -c $(REAL_SRC) -o $@

$(BUILD)/$(TARGET).elf: $(OFILES)
	@mkdir -p $(BUILD)
	@echo "[LD]  $@"
	@$(CXX) $(LDFLAGS) $(OFILES) $(LIBS) -o $@

$(OUTPUT_DIR)/$(TARGET).nro: $(BUILD)/$(TARGET).elf $(OUTPUT_DIR)/$(TARGET).nacp
	@echo "[NRO] $@"
	@elf2nro $< $@ --icon=$(ICON) --nacp=$(OUTPUT_DIR)/$(TARGET).nacp --romfsdir=$(ROMFS)
	@ls -lh $@

clean:
	rm -rf $(BUILD) $(OUTPUT_DIR)/$(TARGET).nro $(OUTPUT_DIR)/$(TARGET).nacp
