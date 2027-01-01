# Builds the runtime as a dylib. Invoked by ios/build.sh with S=<src> O=<out> T=<triple> SDK=<sdk>.
CXX = xcrun -sdk $(SDK) clang++ -target $(T)
FLAGS = -std=c++20 -O2 -g0 -fno-strict-aliasing -I$(S) -w -fvisibility=hidden -fvisibility-inlines-hidden -fno-c++-static-destructors
HOOKS = -Dmmap=w98rt_mmap -Dmunmap=w98rt_munmap -D_exit=w98rt__exit
CHOOKS = -Dmalloc=w98rt_malloc -Dcalloc=w98rt_calloc -Drealloc=w98rt_realloc
SRC = $(filter-out $(S)/host/host.mm $(S)/host/audio.mm $(S)/mac/%,$(wildcard $(S)/*.cpp $(S)/*/*.cpp $(S)/*.mm $(S)/*/*.mm))
OBJ = $(patsubst $(S)/%,$(O)/%.o,$(SRC)) $(O)/heap.o $(O)/bridge.o
LIBS = -framework Foundation -framework Metal -framework QuartzCore -framework CoreGraphics \
       -framework ImageIO -framework CoreText -framework CoreML -framework Accelerate -framework AudioToolbox \
       -framework AVFoundation -framework CoreMedia -framework CoreVideo -framework UniformTypeIdentifiers -framework GameController

$(O)/w98rt.dylib: $(OBJ)
	$(CXX) -dynamiclib -o $@.tmp $(O)/heap.o $(filter-out $(O)/heap.o,$(OBJ)) $(LIBS) -install_name @rpath/w98rt.framework/w98rt \
	    -Wl,-exported_symbol,_w98rt_api -Wl,-dead_strip && strip -x $@.tmp && mv $@.tmp $@
$(O)/%.cpp.o: $(S)/%.cpp $(R)/Makefile
	@mkdir -p $(dir $@)
	$(CXX) $(FLAGS) $(HOOKS) $(CHOOKS) $(XFLAGS) -MMD -MP -c $< -o $@
$(O)/vfs.cpp.o: XFLAGS = -Dvfs_open=w98rt_vfs_open -Dvfs_load=w98rt_vfs_load -Dcd_read_audio=w98rt_cd_read_audio
$(O)/core.cpp.o: XFLAGS = -Dlogf=w98rt_logf
$(O)/%.mm.o: $(S)/%.mm $(R)/Makefile
	@mkdir -p $(dir $@)
	$(CXX) $(FLAGS) $(HOOKS) -fobjc-arc -fmodules -MMD -MP -c $< -o $@
$(O)/bridge.o: $(R)/bridge.mm $(R)/w98rt.h
	@mkdir -p $(O)
	$(CXX) $(FLAGS) -fobjc-arc -fmodules -MMD -MP -c $< -o $@
$(O)/heap.o: $(R)/heap.cpp
	@mkdir -p $(O)
	$(CXX) $(FLAGS) -c $< -o $@
-include $(OBJ:.o=.d)
ifeq ($(SDK),iphoneos)
LIBS += -framework MetalFX
endif
LIBS += -lz
