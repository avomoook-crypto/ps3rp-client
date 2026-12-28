CXX ?= g++
PKG_CONFIG ?= pkg-config
CXXFLAGS ?= -O2 -std=c++17 -Wall -Wextra -Wno-unused-parameter
PKGS := sdl2 libavcodec libavutil libswscale libswresample libcrypto
CPPFLAGS += $(shell $(PKG_CONFIG) --cflags $(PKGS))
LDLIBS += $(shell $(PKG_CONFIG) --libs $(PKGS)) -lpthread

BIN := ps3rp-linux
AVALONIA_NATIVE := avalonia/build/native/libps3rp_native.so
SRC := src/premo.cpp src/media.cpp src/main.cpp
OBJ := $(SRC:.cpp=.o)

all: $(BIN)

$(BIN): $(OBJ)
	$(CXX) $(CXXFLAGS) -o $@ $(OBJ) $(LDLIBS)

%.o: %.cpp src/premo.hpp src/media.hpp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

avalonia-native: $(AVALONIA_NATIVE)

$(AVALONIA_NATIVE): avalonia/Native/bridge.cpp src/premo.cpp src/media.cpp src/premo.hpp src/media.hpp
	mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -fPIC -fvisibility=hidden -DPREMO_DESKTOP -shared $(LDFLAGS) -o $@ $(filter %.cpp,$^) $(LDLIBS)

clean:
	rm -f $(OBJ) $(BIN) $(AVALONIA_NATIVE)

.PHONY: all avalonia-native clean
