CC      = gcc
CXX     = g++
CFLAGS  = -Wall -Wextra -Wformat=2 -Wmissing-prototypes -Wunused-variable \
          -std=c11 -pthread -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -g -O2 \
          -DHF_PROPAGATION_SCRIPT='"$(INSTALL_DIR)/hf-propagation.sh"'
CXXFLAGS = -Wall -Wextra -Wformat=2 -Wunused-variable \
           -std=c++11 -pthread -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -g -O2

#
# Audio backend selection - build BOTH backends into single binary if available
#

# Try to find RtAudio
RTAUDIO_CFLAGS  := $(shell pkg-config --cflags rtaudio 2>/dev/null)
RTAUDIO_LDFLAGS := $(shell pkg-config --libs rtaudio 2>/dev/null)

# If pkg-config fails, try common paths
ifeq ($(RTAUDIO_CFLAGS),)
    # Check for system installation
    ifneq ($(wildcard /usr/include/rtaudio/RtAudio.h),)
        RTAUDIO_CFLAGS = -I/usr/include
        RTAUDIO_LDFLAGS = -lrtaudio
    # Check for local installation
    else ifneq ($(wildcard /usr/local/include/RtAudio.h),)
        RTAUDIO_CFLAGS = -I/usr/local/include
        RTAUDIO_LDFLAGS = -L/usr/local/lib -lrtaudio
    endif
endif

# Check if RtAudio was found
ifneq ($(RTAUDIO_CFLAGS),)
    $(info Building with BOTH PulseAudio + RtAudio backends)
    CFLAGS  += -DUSE_RTAUDIO $(RTAUDIO_CFLAGS)
    CXXFLAGS += -DUSE_RTAUDIO $(RTAUDIO_CFLAGS)
    LDFLAGS = -pthread -lm -lpulse-simple -lpulse -lssl -lcrypto $(RTAUDIO_LDFLAGS) -lstdc++
    AUDIO_SOURCES = audio_rtaudio.cpp
else
    $(info RtAudio not found - building PulseAudio-only version)
    $(info Install librtaudio-devel (SUSE) or librtaudio-dev (Debian) for dual backend support)
    LDFLAGS = -pthread -lm -lpulse-simple -lpulse -lssl -lcrypto
    AUDIO_SOURCES =
endif

#
# Source files
#

SOURCES = main.c log.c args.c stream_common.c control_stream.c pkt0.c pkt7.c \
          seqbuf.c audio_stream.c serial_stream.c serial_port.c \
          serial_tcp_server.c status_log.c hotkeys.c keyboard.c cmdrunner.c \
          netstat.c utils.c rigctld.c civ_control.c freq_validation.c \
          cw_sender.c kiwi_client.c audio_kiwi.c $(AUDIO_SOURCES)

OBJECTS = $(SOURCES:.c=.o)
OBJECTS := $(OBJECTS:.cpp=.o)
DEPS    = $(SOURCES:.c=.d)
DEPS    := $(DEPS:.cpp=.d)
TARGET  = kappanhang

PREFIX      = /usr/local
INSTALL_DIR = $(PREFIX)/bin

SCRIPTS = hf-propagation.sh

TARBALL = kappanhang-project.tar.gz
.PHONY: all clean install uninstall dist help

all: $(TARGET)

$(TARGET): $(OBJECTS)
	$(CXX) $(OBJECTS) -o $(TARGET) $(LDFLAGS)

#
# Compile rules
#

# C++ compilation
%.o: %.cpp
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

# Standard C compilation
%.o: %.c
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

# Pull in auto-generated header dependencies
-include $(DEPS)

#
# Install/uninstall
#

install: all
	install -m 755 $(TARGET) $(INSTALL_DIR)/$(TARGET)
	@for s in $(SCRIPTS); do \
		install -m 755 $$s $(INSTALL_DIR)/$$s; \
		echo "Installed $$s to $(INSTALL_DIR)/$$s"; \
	done
	@echo "Installed $(TARGET) to $(INSTALL_DIR)/$(TARGET)"

uninstall:
	rm -f $(INSTALL_DIR)/$(TARGET)
	@for s in $(SCRIPTS); do \
		rm -f $(INSTALL_DIR)/$$s; \
		echo "Removed $(INSTALL_DIR)/$$s"; \
	done
	@echo "Removed $(INSTALL_DIR)/$(TARGET)"

#
# Distribution
#

dist:
	tar zcvf $(TARBALL) \
		--exclude='*.o' --exclude='*.d' --exclude='$(TARGET)' \
		--exclude='*.backup' --exclude='*.orig' --exclude='$(TARBALL)' \
		*.c *.cpp *.h *.sh LICENSE Makefile doc/ 2>/dev/null || true
	@echo "Created $(TARBALL)"

#
# Clean
#

clean:
	rm -f $(OBJECTS) $(DEPS) $(TARGET) $(TARBALL)

#
# Help
#

help:
	@echo "kappanhang build system"
	@echo ""
	@echo "Build: make clean && make"
	@echo "  Builds with BOTH PulseAudio + RtAudio backends linked"
	@echo "  Binary will have both available (future: --rtaudio flag for runtime selection)"
	@echo ""
	@echo "Targets:"
	@echo "  make             - Build with both backends"
	@echo "  make install     - Install to $(INSTALL_DIR) (binary + scripts)"
	@echo "  make uninstall   - Remove from $(INSTALL_DIR)"
	@echo "  make dist        - Create distribution tarball"
	@echo "  make clean       - Remove build artifacts"
	@echo "  make help        - Show this help"
	@echo ""
	@echo "Backend currently selected at COMPILE TIME via USE_RTAUDIO ifdef"
	@echo "Default: PulseAudio (more compatible)"
	@echo "  To use RtAudio: edit audio_stream.c and change runtime checks"
	@echo ""
	@echo "Dependencies:"
	@echo "  libpulse-dev (Debian/Ubuntu) / libpulse-devel (SUSE)"
	@echo "  librtaudio-dev (Debian/Ubuntu) / librtaudio-devel (SUSE)"
