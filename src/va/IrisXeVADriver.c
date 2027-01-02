// IrisXeVADriver.bundle (v0.70.91): the video driver AppleGVA (VideoToolbox) loads, named by IODVDBundleName.
// It is a thin layer over Apple's Ice Lake driver, which does the work. On Tiger Lake only its decoding runs: filters
// (scaling, colour conversion ...) are precompiled Gen11 shaders or VEBox jobs, and encoding is not implemented in our
// kernel driver. All of it was accepted and never ran, so VideoToolbox got green frames (screen recordings) and no
// encoded frames. Three rules:
//  - setting up a function this GPU cannot run fails, as it does in Apple's driver for an unsupported size:
//    VideoToolbox then does the copy itself (Metal / CPU). A decoder is the exception: it also sets up filters
//    when it starts, and would not start without them;
//  - encoders are not listed: VideoToolbox only takes its software encoder if there is no hardware one;
//  - for some H.264 streams (Apple TV trailers) the decoder smooths every picture: deblocking, with dithering chained to
//    it. It shows the filter's output, which still held an older picture, so the picture is copied there unfiltered.
// The filters stay listed: AppleGVA's decoder looks them up when it starts.
#include <IOSurface/IOSurfaceRef.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <syslog.h>

#define APPLE_DRIVER "/System/Library/Extensions/AppleIntelICLGraphicsVADriver.bundle/Contents/MacOS/AppleIntelICLGraphicsVADriver"

enum { kDecode = 0x1, kFilter = 0x2, kCombined = 0x10, kEncode = 0x20, kVEBoxFirst = 0x200, kHidden = 0x40000000 };
enum { kDeblock = 0x1, kDither = 0x10,         // kFilter
       kShaderScaler = 0x20 };                 // kCombined: 1 = the decoder's own scaler (SFC), 0x20 = shaders

typedef struct Function { uint32_t type, pad; uint64_t sub; uint8_t rest[0x420]; struct Function *next; } Function;
typedef struct { uint32_t engineCount; uint32_t **engines; uint32_t listCount; Function **lists; } Functions;   // lists: chained functions
typedef struct { uint32_t pluginID, reserved; Functions *functions; } Info;
typedef struct Wanted { uint32_t type, pad; uint64_t sub; uint8_t rest[0x28]; struct Wanted *next; } Wanted;    // a function to set up
typedef struct { uint32_t count; Wanted **chains; } WantedList;
typedef struct { WantedList *list; void *handle; } Request;
typedef int (*CreateContexts)(void *device, Request *request);
typedef struct { IOSurfaceRef from, to; } SmoothArgs;                                                          // the start of it
typedef struct { uint32_t type, pad; uint64_t sub; void *rest[2]; void *args; } Command;                       // the start of it
typedef struct { uint32_t count; Command **commands; } CommandList;
typedef int (*Schedule)(void *device, CommandList *list, void *started);
typedef struct { void *head[3]; CreateContexts createContexts; void *mid[7]; Schedule schedule; } API;         // the start of it
_Static_assert(sizeof(Function) == 0x438 && offsetof(Wanted, next) == 0x38, "Apple's function records");
_Static_assert(offsetof(Command, args) == 0x20 && offsetof(API, schedule) == 0x58, "Apple's commands");

typedef int (*Create)(API **api, const void *config, Info *info);
typedef int (*Destroy)(void *api);
static Create sCreate;
static Destroy sDestroy;
static CreateContexts sCreateContexts;
static Schedule sSchedule;

static void load(void) {
    void *h = dlopen(APPLE_DRIVER, RTLD_LAZY | RTLD_LOCAL);
    if (h) {
        sCreate = (Create)dlsym(h, "AVD_CreateAVDAccelerator");
        sDestroy = (Destroy)dlsym(h, "AVD_DestroyAVDAccelerator");
    }
    if (!sCreate || !sDestroy) syslog(LOG_ERR, "IrisXeVADriver: Apple's Ice Lake video driver not loaded");
}
static int loaded(void) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, load);
    return sCreate && sDestroy;
}

static int runsHere(uint32_t type, uint64_t sub) {
    return !(type == kFilter || type == kEncode || type >= kVEBoxFirst || (type == kCombined && sub == kShaderScaler));
}
static int createContexts(void *device, Request *q) {
    const WantedList *l = q ? q->list : NULL;
    int runs = 1, decodes = 0;
    for (uint32_t i = 0; l && l->chains && i < l->count; i++)
        for (const Wanted *w = l->chains[i]; w; w = w->next) {
            runs &= runsHere(w->type, w->sub);
            decodes |= w->type == kDecode;
        }
    if (!runs && !decodes) return 9;           // what Apple's driver answers when the GPU can't
    return sCreateContexts(device, q);
}
static void copyPicture(IOSurfaceRef from, IOSurfaceRef to) {
    size_t planes = IOSurfaceGetPlaneCount(from);
    if (from == to || !planes || planes != IOSurfaceGetPlaneCount(to) || IOSurfaceGetPixelFormat(from) != IOSurfaceGetPixelFormat(to)) return;
    if (IOSurfaceLock(from, kIOSurfaceLockReadOnly, NULL)) return;
    if (!IOSurfaceLock(to, 0, NULL)) {
        for (size_t p = 0; p < planes; p++) {
            const uint8_t *s = IOSurfaceGetBaseAddressOfPlane(from, p);
            uint8_t *d = IOSurfaceGetBaseAddressOfPlane(to, p);
            size_t sRow = IOSurfaceGetBytesPerRowOfPlane(from, p), dRow = IOSurfaceGetBytesPerRowOfPlane(to, p);
            size_t sRows = IOSurfaceGetHeightOfPlane(from, p), dRows = IOSurfaceGetHeightOfPlane(to, p);
            size_t n = sRow < dRow ? sRow : dRow, rows = sRows < dRows ? sRows : dRows;
            for (size_t y = 0; s && d && y < rows; y++) memcpy(d + y * dRow, s + y * sRow, n);
        }
        IOSurfaceUnlock(to, 0, NULL);
    }
    IOSurfaceUnlock(from, kIOSurfaceLockReadOnly, NULL);
}
static int schedule(void *device, CommandList *l, void *started) {
    int r = sSchedule(device, l, started);     // a decode is finished when this returns: our kernel driver waits for it
    for (uint32_t i = 0; !r && l && i < l->count; i++) {
        const Command *c = l->commands[i];
        const SmoothArgs *a = c && c->type == kFilter && (c->sub == kDeblock || c->sub == kDither) ? c->args : NULL;
        if (a && a->from && a->to) copyPicture(a->from, a->to);
    }
    return r;
}
static int known(const Functions *c) {         // engines: render, video, VEBox
    static const uint32_t ids[3] = { 0x3ea, 0x3e9, 0x3eb };
    if (!c || c->engineCount != 3 || !c->engines || !c->lists) return 0;
    for (int i = 0; i < 3; i++) if (!c->engines[i] || *c->engines[i] != ids[i]) return 0;
    return 1;
}

__attribute__((visibility("default"))) int AVD_CreateAVDAccelerator(API **api, const void *config, Info *info) {
    if (!loaded()) return 10;
    int r = sCreate(api, config, info);
    if (r || !info) return r;
    if (!known(info->functions)) { syslog(LOG_ERR, "IrisXeVADriver: unknown function list, left as it is"); return 0; }
    for (uint32_t i = 0; i < info->functions->listCount; i++)
        for (Function *f = info->functions->lists[i]; f && f->type; f = f->next) if (f->type == kEncode) f->type = kHidden;
    sCreateContexts = (*api)->createContexts;
    (*api)->createContexts = createContexts;
    sSchedule = (*api)->schedule;
    (*api)->schedule = schedule;
    return 0;
}
__attribute__((visibility("default"))) int AVD_DestroyAVDAccelerator(void *api) { return loaded() ? sDestroy(api) : 10; }
