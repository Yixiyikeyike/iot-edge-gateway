# =========================================================
# 边缘网关 Makefile
#
# 交叉编译：默认使用 Buildroot 生成的工具链前缀，
# 可以用 CROSS= 覆盖，例如：
#   make CROSS=arm-linux-gnueabihf-
# 本机调试（在 x86 上直接跑）：
#   make CROSS=
# =========================================================

CROSS   ?= arm-buildroot-linux-gnueabihf-
CC      := $(CROSS)gcc
STRIP   := $(CROSS)strip

CFLAGS  := -std=gnu11 -Wall -Wextra -O2 -g -pthread -Iinclude
LDFLAGS := -pthread
# 依赖库：SQLite3 / paho.mqtt.c / cJSON / 数学库
LIBS    := -lsqlite3 -lpaho-mqtt3c -lcjson -lm

SRCS := \
	src/main.c \
	src/config.c \
	src/log.c \
	src/device.c \
	src/queue.c \
	src/storage.c \
	src/collector.c \
	src/alarm.c \
	src/actuator.c \
	src/mqtt_client.c \
	src/status_srv.c

OBJS := $(SRCS:src/%.c=build/%.o)

TARGETS := build/gateway build/sensor_sim build/cmd_sim

.PHONY: all clean install strip

all: $(TARGETS)

build:
	@mkdir -p build

build/%.o: src/%.c include/gw.h | build
	@echo "  CC  $<"
	@$(CC) $(CFLAGS) -c $< -o $@

build/gateway: $(OBJS) | build
	@echo "  LD  $@"
	@$(CC) $(OBJS) -o $@ $(LDFLAGS) $(LIBS)

build/sensor_sim: tools/sensor_sim.c | build
	@echo "  CC  $<"
	@$(CC) $(CFLAGS) $< -o $@ $(LDFLAGS) $(LIBS)

build/cmd_sim: tools/cmd_sim.c | build
	@echo "  CC  $<"
	@$(CC) $(CFLAGS) $< -o $@ $(LDFLAGS) $(LIBS)

# 安装到 rootfs（通常由 Buildroot overlay 完成，这里留作手工部署用）
install: all
	install -d $(DESTDIR)/usr/bin
	install -m 0755 build/gateway    $(DESTDIR)/usr/bin/gateway
	install -m 0755 build/sensor_sim $(DESTDIR)/usr/bin/sensor_sim
	install -m 0755 build/cmd_sim    $(DESTDIR)/usr/bin/cmd_sim
	install -d $(DESTDIR)/etc
	install -m 0644 config/gateway.conf $(DESTDIR)/etc/gateway.conf

strip: all
	$(STRIP) $(TARGETS)

clean:
	rm -rf build
