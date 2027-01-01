CXX = clang++
FLAGS = -std=c++20 -O2 -g -fno-strict-aliasing -Isrc -Wall -Wno-unused-function -Wno-unused-variable -Wno-missing-field-initializers -Wno-unused-parameter
B ?= build
SRC = $(wildcard src/*.cpp src/*/*.cpp src/*.mm src/*/*.mm)
OBJ = $(patsubst src/%,$(B)/%.o,$(SRC))
LIBS = -framework Cocoa -framework Metal -framework MetalKit -framework QuartzCore -framework MetalFX -framework GameController -framework AudioToolbox -framework CoreAudio -framework ImageIO -framework CoreGraphics -framework CoreML -framework Accelerate -framework UniformTypeIdentifiers -framework CoreText -framework AVFoundation
all: $(B)/w98
$(B)/w98: $(OBJ)
	$(CXX) -o $@.tmp $^ $(LIBS) && mv $@.tmp $@
$(B)/%.cpp.o: src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(FLAGS) -MMD -c $< -o $@
$(B)/%.mm.o: src/%.mm
	@mkdir -p $(dir $@)
	$(CXX) $(FLAGS) -fobjc-arc -MMD -c $< -o $@
-include $(OBJ:.o=.d)
TESTS ?= cpu cpu16 dcpu dvga dsnd gfx audio d3d gdi media ui pack
test: all
	for t in $(TESTS); do BIN=$(abspath $(B))/w98 tests/$$t/run.sh || exit 1; done
.PHONY: all test play app clean
play: all
	tests/play/run.sh
app: all
	tools/bundle.sh $(B)/w98 $(B)/w98.app
clean:
	rm -rf $(B)
LIBS += -lz
