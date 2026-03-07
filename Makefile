CC      = gcc
CXX     = g++
CFLAGS  = -Wall -Wextra -Wformat=2 -Wmissing-prototypes -Wunused-variable \
          -std=c11 -pthread -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -g -O2
CXXFLAGS = -Wall -Wextra -Wformat=2 -Wunused-variable \
           -std=c++11 -pthread -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -g -O2

#
# Audio backend selection
#

USE_RTAUDIO ?= 0

ifeq ($(USE_RTAUDIO),1)
    $(info Building with RtAudio backend)
    
    # Try pkg-config first
    RTAUDIO_CFLAGS  := $(shell pkg-config --cflags rtaudio 2>/dev/null)
    RTAUDIO_LDFLAGS := $(shell pkg-config --libs rtaudio 2>/dev/null)
    
    # If pkg-config fails, try common paths
    ifeq ($(RTAUDIO_CFLAGS),)
        $(info RtAudio pkg-config not found, trying common paths...)
        # Check for system installation
        ifneq ($(wildcard /usr/include/rtaudio/RtAudio.h),)
            $(info Found RtAudio at /usr/include/rtaudio/)
            RTAUDIO_CFLAGS = -I/usr/include
            RTAUDIO_LDFLAGS = -lrtaudio
        # Check for local installation
        else ifneq ($(wildcard /usr/local/include/RtAudio.h),)
            $(info Found RtAudio at /usr/local/include/)
            RTAUDIO_CFLAGS = -I/usr/local/include
            RTAUDIO_LDFLAGS = -L/usr/local/lib -lrtaudio
        else
            $(error RtAudio not found! Install librtaudio-devel (SUSE/RPM) or librtaudio-dev (Debian/Ubuntu))
        endif
    endif
    
    CFLAGS  += -DUSE_RTAUDIO $(RTAUDIO_CFLAGS)
    CXXFLAGS += -DUSE_RTAUDIO $(RTAUDIO_CFLAGS)
    LDFLAGS = -pthread -lm $(RTAUDIO_LDFLAGS) -lstdc++
    AUDIO_SOURCES = audio_rtaudio.cpp
else
    $(info Building with PulseAudio backend)
    LDFLAGS = -pthread -lm -lpulse-simple -lpulse
    AUDIO_SOURCES =
endif

#
# Source files
#

SOURCES = main.c log.c args.c stream_common.c control_stream.c pkt0.c pkt7.c \
          seqbuf.c audio_stream.c serial_stream.c serial_port.c \
          serial_tcp_server.c status_log.c hotkeys.c keyboard.c cmdrunner.c \
          netstat.c utils.c rigctld.c civ_control.c $(AUDIO_SOURCES)

OBJECTS = $(SOURCES:.c=.o)
OBJECTS := $(OBJECTS:.cpp=.o)
DEPS    = $(SOURCES:.c=.d)
DEPS    := $(DEPS:.cpp=.d)
TARGET  = kappanhang

PREFIX      = /usr/local
INSTALL_DIR = $(PREFIX)/bin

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
	sudo install -m 755 $(TARGET) $(INSTALL_DIR)/$(TARGET)
	@echo "Installed $(TARGET) to $(INSTALL_DIR)/$(TARGET)"

uninstall:
	sudo rm -f $(INSTALL_DIR)/$(TARGET)
	@echo "Removed $(INSTALL_DIR)/$(TARGET)"

#
# Distribution
#

dist:
	tar zcvf $(TARBALL) \
		--exclude='*.o' --exclude='*.d' --exclude='$(TARGET)' \
		--exclude='*.backup' --exclude='*.orig' --exclude='$(TARBALL)' \
		*.c *.cpp *.h LICENSE Makefile doc/ 2>/dev/null || true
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
	@echo "Targets:"
	@echo "  make                 - Build with PulseAudio (default)"
	@echo "  make USE_RTAUDIO=1   - Build with RtAudio"
	@echo "  make install         - Install to $(INSTALL_DIR) (uses sudo)"
	@echo "  make uninstall       - Remove from $(INSTALL_DIR) (uses sudo)"
	@echo "  make dist            - Create distribution tarball"
	@echo "  make clean           - Remove build artifacts"
	@echo "  make help            - Show this help"
	@echo ""
	@echo "Audio backends:"
	@echo "  PulseAudio  - Default, works with all Linux distros"
	@echo "  RtAudio     - Lower latency, fixes stereo hickups"
	@echo ""
	@echo "Dependencies:"
	@echo "  PulseAudio: libpulse-dev (Debian/Ubuntu) / libpulse-devel (SUSE)"
	@echo "  RtAudio:    librtaudio-dev (Debian/Ubuntu) / librtaudio-devel (SUSE)"
	@echo ""
	@echo "Examples:"
	@echo "  make clean && make                    # Build PulseAudio version"
	@echo "  make clean && make USE_RTAUDIO=1      # Build RtAudio version"
	@echo "  make install                          # Install current build"
