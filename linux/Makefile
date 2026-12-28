# IoTAPS on Linux and Raspberry Pi: libiotaps.a, the hello example and the gateway.
#   make -C linux              (needs g++, OpenSSL headers: apt install g++ libssl-dev)
#   ARDUINO_LIBS=... make      where "MQTT" and "ArduinoJson" are (sketchbook libraries)
#
# A program of your own: write setup() and loop() as in a sketch, then link it with
# build/libiotaps.a, build/main.o and -lssl -lcrypto (see the hello rule).
ROOT := $(abspath ..)
ARDUINO_LIBS ?= $(HOME)/Arduino/libraries
BUILD := $(ROOT)/linux/build
CXX ?= g++
CC ?= gcc
CXXFLAGS ?= -std=c++17 -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers
CFLAGS ?= -O2 -g
DEFS := -DIOTAPS_LINUX -DARDUINO=10819 -DARDUINOJSON_ENABLE_PROGMEM=0
INCLUDES := -I$(ROOT)/linux/shim -I$(ROOT)/linux -I$(ROOT)/src -I$(ARDUINO_LIBS)/ArduinoJson/src -I$(ARDUINO_LIBS)/MQTT/src
LIBS := -lssl -lcrypto -lpthread

LIB_CXX := $(ROOT)/src/iotaps/Core.cpp $(ROOT)/src/iotaps/Protocol.cpp $(ROOT)/src/iotaps/Values.cpp \
           $(ROOT)/src/iotaps/Ota.cpp $(ROOT)/src/iotaps/Sha256.cpp $(ROOT)/src/iotaps/Ed25519.cpp $(ROOT)/src/iotaps/MqttSession.cpp \
           $(ROOT)/src/iotaps/SetupCode.cpp $(ROOT)/src/iotaps/WifiList.cpp $(ROOT)/src/iotaps/WifiChange.cpp \
           $(ROOT)/linux/shim/Shim.cpp $(ROOT)/linux/LinuxClients.cpp $(ROOT)/linux/LinuxPlatform.cpp \
           $(ARDUINO_LIBS)/MQTT/src/MQTTClient.cpp
LIB_C := $(wildcard $(ARDUINO_LIBS)/MQTT/src/lwmqtt/*.c)
obj = $(BUILD)/obj/$(subst /,_,$(subst $(ROOT)/,,$(subst $(ARDUINO_LIBS)/,lib/,$(1)))).o
LIB_OBJS := $(foreach f,$(LIB_CXX) $(LIB_C),$(call obj,$(f)))
HEADERS := $(wildcard $(ROOT)/src/*.h $(ROOT)/src/iotaps/*.h $(ROOT)/linux/*.h $(ROOT)/linux/shim/*.h)

all: $(BUILD)/libiotaps.a $(BUILD)/iotaps-hello $(BUILD)/iotaps-gateway

$(BUILD)/libiotaps.a: $(LIB_OBJS)
	@mkdir -p $(dir $@)
	ar rcs $@ $^

define compile_cxx
$(call obj,$(1)): $(1) $(HEADERS)
	@mkdir -p $(BUILD)/obj
	$(CXX) $(CXXFLAGS) $(DEFS) $(INCLUDES) -c $(1) -o $$@
endef
define compile_c
$(call obj,$(1)): $(1)
	@mkdir -p $(BUILD)/obj
	$(CC) $(CFLAGS) -I$(ARDUINO_LIBS)/MQTT/src -c $(1) -o $$@
endef
$(foreach f,$(LIB_CXX) $(ROOT)/linux/main.cpp $(ROOT)/linux/examples/hello.cpp $(wildcard $(ROOT)/linux/gateway/*.cpp),$(eval $(call compile_cxx,$(f))))
$(foreach f,$(LIB_C),$(eval $(call compile_c,$(f))))

$(BUILD)/iotaps-hello: $(call obj,$(ROOT)/linux/examples/hello.cpp) $(call obj,$(ROOT)/linux/main.cpp) $(BUILD)/libiotaps.a
	$(CXX) -o $@ $^ $(LIBS)

GATEWAY_OBJS := $(foreach f,$(wildcard $(ROOT)/linux/gateway/*.cpp),$(call obj,$(f)))
$(BUILD)/iotaps-gateway: $(GATEWAY_OBJS) $(BUILD)/libiotaps.a
	$(if $(GATEWAY_OBJS),$(CXX) -o $@ $^ $(LIBS),@echo "no gateway sources yet")

clean:
	rm -rf $(BUILD)

.PHONY: all clean
