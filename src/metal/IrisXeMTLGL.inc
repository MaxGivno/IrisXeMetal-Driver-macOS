// v0.70.74: OpenGL. Apple's AppleMetalOpenGLRenderer runs OpenGL on any Metal driver, but its shaders are not AIR:
// -[MTLFunction bitcodeData] holds a compact IR (bitcodeType 1). MTLCompiler turns it into AIR with a plug-in of that
// renderer (libGLDPlugin32023.dylib, "oglCodeGenService..."); we call the same plug-in, then our compiler gets the
// AIR like any app's. The plug-in is loaded only in programs that use OpenGL.
// The renderer then binds only the textures, samplers and buffers it finds in the pipeline's reflection, so those
// pipelines (only those) get one, read from the AIR's metadata.

typedef void *XeLLVM;
struct XeGLArgInfo { uint32_t type, index, size, texType; bool depth; char name[64]; };   // type: MTLArgumentType
static struct {
    XeLLVM (*generate)(XeLLVM, const void *, size_t, const void *, size_t, void **, size_t *);
    XeLLVM (*newContext)(void); void (*freeContext)(XeLLVM); void (*freeModule)(XeLLVM);
    XeLLVM (*write)(XeLLVM); const char *(*bufStart)(XeLLVM); size_t (*bufSize)(XeLLVM); void (*freeBuf)(XeLLVM);
    unsigned (*namedCount)(XeLLVM, const char *); void (*namedGet)(XeLLVM, const char *, XeLLVM *);
    unsigned (*nodeCount)(XeLLVM); void (*nodeGet)(XeLLVM, XeLLVM *);
    const char *(*mdString)(XeLLVM, unsigned *); XeLLVM (*isInt)(XeLLVM); unsigned long long (*intValue)(XeLLVM);
} gGL;

// the operands of a metadata node; false if it is not a node of 1 .. max operands
static bool glNode(XeLLVM node, XeLLVM *out, unsigned max, unsigned *n) {
    unsigned len;
    if (!node || gGL.mdString(node, &len) || gGL.isInt(node)) return false;
    *n = gGL.nodeCount(node);
    if (!*n || *n > max) return false;
    gGL.nodeGet(node, out);
    return true;
}
static bool glIs(XeLLVM v, const char *s) {
    unsigned len = 0;
    const char *t = v ? gGL.mdString(v, &len) : NULL;
    return t && len == strlen(s) && !memcmp(t, s, len);
}
// "texture2d<float, sample>", "depthcube<..": the MTLTextureType
static void glTextureType(const char *t, unsigned len, struct XeGLArgInfo *x) {
    static const struct { const char *name; uint32_t type; } kinds[] = {
        { "1d<", 0 }, { "1d_array<", 1 }, { "2d<", 2 }, { "2d_array<", 3 }, { "2d_ms<", 4 }, { "cube<", 5 }, { "cube_array<", 6 }, { "3d<", 7 }, { "_buffer<", 9 } };
    if (!t || len < 5) return;
    x->depth = !memcmp(t, "depth", 5);
    unsigned skip = x->depth ? 5 : 7;
    for (unsigned i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
        size_t n = strlen(kinds[i].name);
        if (len >= skip + n && !memcmp(t + skip, kinds[i].name, n)) x->texType = kinds[i].type;
    }
}
// !air.vertex / !air.fragment = !{ !{ function, outputs, !{ !{ i32 n, !"air.texture", !"air.location_index", i32 i, .. }, .. } } }
static unsigned glArguments(XeLLVM m, struct XeGLArgInfo *out, unsigned max) {
    static const char *const stage[] = { "air.vertex", "air.fragment" };
    unsigned found = 0;
    for (int s = 0; s < 2; s++) {
        XeLLVM fn[8], entry[8], arg[128], f[64]; unsigned nf, ne, na;
        if (gGL.namedCount(m, stage[s]) != 1) continue;
        gGL.namedGet(m, stage[s], fn);
        if (!glNode(fn[0], entry, 8, &ne) || ne < 3 || !glNode(entry[2], arg, 128, &na)) continue;
        for (unsigned a = 0; a < na && found < max; a++) {
            if (!glNode(arg[a], f, 64, &nf) || nf < 4) continue;
            struct XeGLArgInfo x = {0};
            if (glIs(f[1], "air.buffer")) x.type = 0;
            else if (glIs(f[1], "air.texture")) x.type = 2;
            else if (glIs(f[1], "air.sampler")) x.type = 3;
            else continue;
            bool have = false;
            for (unsigned k = 2; k + 1 < nf; k++) {
                unsigned len = 0;
                if (glIs(f[k], "air.location_index") && f[k + 1] && gGL.isInt(f[k + 1])) { x.index = (uint32_t)gGL.intValue(f[k + 1]); have = true; }
                else if (glIs(f[k], "air.arg_type_size") && f[k + 1] && gGL.isInt(f[k + 1])) x.size = (uint32_t)gGL.intValue(f[k + 1]);
                else if (glIs(f[k], "air.arg_type_name")) glTextureType(gGL.mdString(f[k + 1], &len), len, &x);
                else if (glIs(f[k], "air.arg_name")) { const char *t = gGL.mdString(f[k + 1], &len); if (t) snprintf(x.name, sizeof(x.name), "%.*s", (int)len, t); }
            }
            if (have) out[found++] = x;
        }
    }
    return found;
}

// what the renderer reads from the reflection: vertex / fragmentArguments and the plug-in's own data
@interface IrisXeMTLGLArgument : NSObject { @public struct XeGLArgInfo i; } @end
@implementation IrisXeMTLGLArgument
- (NSString *)name { return [NSString stringWithUTF8String:i.name]; }
- (NSUInteger)type { return i.type; }
- (NSUInteger)index { return i.index; }
- (NSUInteger)access { return 0; }
- (BOOL)isActive { return YES; }
- (BOOL)isUsed { return YES; }
- (BOOL)isArgument { return YES; }
- (NSUInteger)arrayLength { return 1; }
- (NSUInteger)bufferDataSize { return i.size; }
- (NSUInteger)bufferAlignment { return 16; }
- (NSUInteger)textureType { return i.texType; }
- (NSUInteger)textureDataType { return MTLDataTypeFloat; }
- (BOOL)isDepthTexture { return i.depth; }
- (NSMethodSignature *)methodSignatureForSelector:(SEL)s { return xe_texSig(self, _cmd, s); }
- (void)forwardInvocation:(NSInvocation *)inv { xe_texForward(self, _cmd, inv); }
@end
@interface IrisXeMTLGLReflection : NSObject { @public NSArray *va, *fa; id vr, fr; } @end
@implementation IrisXeMTLGLReflection
- (NSArray *)vertexArguments { return va; }
- (NSArray *)fragmentArguments { return fa; }
- (id)vertexPluginReturnData { return vr; }
- (id)fragmentPluginReturnData { return fr; }
- (NSUInteger)usageFlags { return 0; }
- (id)performanceStatistics { return nil; }
- (NSMethodSignature *)methodSignatureForSelector:(SEL)s { return xe_texSig(self, _cmd, s); }
- (void)forwardInvocation:(NSInvocation *)inv { xe_texForward(self, _cmd, inv); }
- (void)dealloc { [va release]; [fa release]; [vr release]; [fr release]; [super dealloc]; }
@end

static bool glLoad(void) {
    static bool ok;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        // 32023: the Metal compiler of macOS 15 and 26. The file is only in the dyld shared cache, so it can't be looked for.
        void *h = dlopen("/System/Library/Extensions/AppleMetalOpenGLRenderer.bundle/Contents/PlugIns/libGLDPlugin32023.dylib", RTLD_LAZY | RTLD_LOCAL);
        if (!h) { os_log_error(gLog, "IrisXeMTL: OpenGL shader plug-in not loaded: %{public}s", dlerror()); return; }
        const struct { const char *name; void **f; } sym[] = {
            { "oglCodeGenServiceGenerateIRWithPluginDataAndPluginReturnData", (void **)&gGL.generate },
            { "LLVMContextCreate", (void **)&gGL.newContext }, { "LLVMContextDispose", (void **)&gGL.freeContext }, { "LLVMDisposeModule", (void **)&gGL.freeModule },
            { "LLVMWriteBitcodeToMemoryBuffer", (void **)&gGL.write }, { "LLVMGetBufferStart", (void **)&gGL.bufStart },
            { "LLVMGetBufferSize", (void **)&gGL.bufSize }, { "LLVMDisposeMemoryBuffer", (void **)&gGL.freeBuf },
            { "LLVMGetNamedMetadataNumOperands", (void **)&gGL.namedCount }, { "LLVMGetNamedMetadataOperands", (void **)&gGL.namedGet },
            { "LLVMGetMDNodeNumOperands", (void **)&gGL.nodeCount }, { "LLVMGetMDNodeOperands", (void **)&gGL.nodeGet },
            { "LLVMGetMDString", (void **)&gGL.mdString }, { "LLVMIsAConstantInt", (void **)&gGL.isInt }, { "LLVMConstIntGetZExtValue", (void **)&gGL.intValue },
        };
        for (unsigned i = 0; i < sizeof(sym) / sizeof(sym[0]); i++)
            if (!(*sym[i].f = dlsym(h, sym[i].name))) { os_log_error(gLog, "IrisXeMTL: OpenGL shader plug-in: no %{public}s", sym[i].name); return; }
        void (*init)(void) = (void (*)(void))dlsym(h, "oglCodeGenServiceInitialize");
        if (!init) { os_log_error(gLog, "IrisXeMTL: OpenGL shader plug-in: no initializer"); return; }
        init();
        ok = true;
    });
    return ok;
}

static NSUInteger glBitcodeType(id fn) {
    SEL s = sel_registerName("bitcodeType");
    return fn && [fn respondsToSelector:s] ? ((NSUInteger (*)(id, SEL))objc_msgSend)(fn, s) : 0;
}
// an OpenGL function's AIR (@"air"), arguments (@"args") and plug-in data (@"ret"), kept with the function; nil if it can't be translated
static char kXeGLFunction;
static NSDictionary *glFunction(id fn, NSData *ir) {
    @synchronized ([IrisXeMTLGLReflection class]) {
        NSDictionary *have = objc_getAssociatedObject(fn, &kXeGLFunction);
        if (have || !glLoad()) return have;
        SEL s = sel_registerName("pluginData");
        id pd = [fn respondsToSelector:s] ? ((id (*)(id, SEL))objc_msgSend)(fn, s) : nil;
        if (![pd isKindOfClass:[NSData class]]) pd = nil;
        void *ret = NULL; size_t retLen = 0;
        XeLLVM cx = gGL.newContext(), m = gGL.generate(cx, ir.bytes, ir.length, [pd bytes], [pd length], &ret, &retLen);
        if (m) {
            static struct XeGLArgInfo info[64];            // (under the lock)
            unsigned n = glArguments(m, info, 64);
            NSMutableArray *args = [NSMutableArray array];
            for (unsigned i = 0; i < n; i++) { IrisXeMTLGLArgument *a = [[IrisXeMTLGLArgument alloc] init]; a->i = info[i]; [args addObject:a]; [a release]; }
            NSMutableDictionary *r = [NSMutableDictionary dictionaryWithObject:args forKey:@"args"];
            XeLLVM b = gGL.write(m);
            if (b) { [r setObject:[NSData dataWithBytes:gGL.bufStart(b) length:gGL.bufSize(b)] forKey:@"air"]; gGL.freeBuf(b); }
            if (ret && retLen) {                           // the renderer reads it as dispatch data
                dispatch_data_t dd = dispatch_data_create(ret, retLen, NULL, DISPATCH_DATA_DESTRUCTOR_DEFAULT);
                [r setObject:(id)dd forKey:@"ret"];
                dispatch_release(dd);
            }
            gGL.freeModule(m);
            if (b) { have = r; objc_setAssociatedObject(fn, &kXeGLFunction, r, OBJC_ASSOCIATION_RETAIN); }
        }
        gGL.freeContext(cx);
        if (!have) os_log_error(gLog, "IrisXeMTL: an OpenGL shader could not be translated to AIR (%lu bytes)", (unsigned long)ir.length);
        return have;
    }
}
static id glReflection(id desc) {                          // after the pipeline was made; nil for other programs' pipelines
    id vf = ((id (*)(id, SEL))objc_msgSend)(desc, sel_registerName("vertexFunction"));
    id ff = ((id (*)(id, SEL))objc_msgSend)(desc, sel_registerName("fragmentFunction"));
    NSDictionary *v = vf ? objc_getAssociatedObject(vf, &kXeGLFunction) : nil, *f = ff ? objc_getAssociatedObject(ff, &kXeGLFunction) : nil;
    if (!v && !f) return nil;
    IrisXeMTLGLReflection *r = [[IrisXeMTLGLReflection alloc] init];
    r->va = [([v objectForKey:@"args"] ?: [NSArray array]) retain]; r->vr = [[v objectForKey:@"ret"] retain];
    r->fa = [([f objectForKey:@"args"] ?: [NSArray array]) retain]; r->fr = [[f objectForKey:@"ret"] retain];
    return [r autorelease];
}
