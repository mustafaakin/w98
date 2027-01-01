#pragma once
#include "dd.h"
#include "gpu.h"

namespace dd {
// Bind color/depth for 3D work, creating and syncing GPU copies. Returns false if unavailable.
bool gpu_begin(Surf* rt, Surf* z, bool& have_z);
void gpu_wrote(Surf* rt, Surf* z);
// Texture for sampling. keyed reports whether a color key was baked in.
void* gpu_texture(Surf* s, bool want_key, int& levels, bool& keyed);
}
