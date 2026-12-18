CC      ?= gcc
CFLAGS  ?= -O3 -Wall -Wextra -std=gnu11 -Icommon
PKG_CFG ?= pkg-config

SERVER_CFLAGS := $(CFLAGS) $(shell $(PKG_CFG) --cflags libavcodec libavutil)
SERVER_LIBS   := $(shell $(PKG_CFG) --libs libavcodec libavutil)

CLIENT_CFLAGS := $(CFLAGS) $(shell $(PKG_CFG) --cflags libavcodec libavutil libswscale sdl2)
CLIENT_LIBS   := $(shell $(PKG_CFG) --libs libavcodec libavutil libswscale sdl2)

.PHONY: all server client clean

all: server client

server: whdmi_server
client: whdmi_client

whdmi_server: server/server.c server/v4l2_capture.c server/hid_touch.c common/yuv_convert.c
	$(CC) $(SERVER_CFLAGS) $^ -o $@ $(SERVER_LIBS)

whdmi_client: client/client.c client/touch_input.c
	$(CC) $(CLIENT_CFLAGS) $^ -o $@ $(CLIENT_LIBS)

clean:
	rm -f whdmi_server whdmi_client
