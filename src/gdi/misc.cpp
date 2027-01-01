// Metafile and pixel format entry points. Metafiles are accepted but not recorded.
#include "gdi.h"
using namespace gdi;

namespace {
struct Meta : Obj { Meta() : Obj(T_META) {} static bool is(Type t) { return t == T_META; } };
}
GAPI(CreateMetaFileA, 1) { return dc_new(K_MEM)->h; }
GAPI(CloseMetaFile, 1) { DC* d = dc_get(a[0]); if (!d || d->kind != K_MEM) return 0; dc_free(d); return obj_add(new Meta); }
GAPI(CopyMetaFileA, 2) { return as<Meta>(a[0]) ? obj_add(new Meta) : 0; }
GAPI(DeleteMetaFile, 1) { if (!as<Meta>(a[0])) return 0; obj_del(a[0]); return 1; }
GAPI(PlayMetaFile, 2) { return as<Meta>(a[1]) != nullptr; }
GAPI(EnumMetaFile, 4) { return as<Meta>(a[1]) != nullptr; }
GAPI(PlayMetaFileRecord, 4) { return 0; }
