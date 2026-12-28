ifndef PS4_PAYLOAD_SDK
$(error PS4_PAYLOAD_SDK environment variable is not set)
endif

include $(PS4_PAYLOAD_SDK)/toolchain/orbis.mk

TARGET := ps4_wifi_remote.elf
CFLAGS := -O2 -Wall -Wextra -I../shared
LDFLAGS := -lpthread -lSceSystemService -lSceUserService

SRCS := src/main.c src/ps4_daemon_control.c ../shared/http_server.c

all: $(TARGET)

$(TARGET): $(SRCS)
	$(CC) $(CFLAGS) -o $@ $(SRCS) $(LDFLAGS)

clean:
	rm -f $(TARGET)

.PHONY: all clean
