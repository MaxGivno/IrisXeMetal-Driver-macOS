// irisxe-gltest (v0.70.74): hardware OpenGL through Apple's AppleMetalOpenGLRenderer and IrisXeMTLDriver.
//   sudo sysctl debug.irisxe_opengl=1 && IRISXE_MTL=1 build/irisxe-gltest
// Draws off screen and compares pixels: shaders, texture updates between draws, blending, uniforms, and the 10-bit and
// half float targets and IOSurfaces that Photos shows big photos with. Exit 0 = all PASS.
#define GL_SILENCE_DEPRECATION
#import <Foundation/Foundation.h>
#import <OpenGL/OpenGL.h>
#import <OpenGL/CGLIOSurface.h>
#import <OpenGL/gl.h>
#import <OpenGL/glext.h>
#import <IOSurface/IOSurface.h>
#import <mach-o/dyld.h>
#import <execinfo.h>
#import <signal.h>
#import <unistd.h>
enum { W = 512 };
static int bad;
static void crashed(int s) { void *a[40]; int n = backtrace(a, 40); dprintf(1, "\nCRASH signal %d\n", s); backtrace_symbols_fd(a, n, 1); _exit(128 + s); }
static void want(const char *what, const int *p, int r, int g, int b, int tol) {
    int ok = abs(p[0] - r) <= tol && abs(p[1] - g) <= tol && abs(p[2] - b) <= tol; if (!ok) bad++;
    printf("  %s %s: got %d,%d,%d want %d,%d,%d\n", ok ? "PASS" : "FAIL", what, p[0], p[1], p[2], r, g, b);
}
static void check(const char *what, int x, int y, int r, int g, int b) {
    unsigned char p[4] = {0}; glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p); int q[3] = { p[0], p[1], p[2] }; want(what, q, r, g, b, 3);
}
static GLuint prog(const char *v, const char *f) {
    GLuint p = glCreateProgram(); const char *src[2] = { v, f }; GLenum k[2] = { GL_VERTEX_SHADER, GL_FRAGMENT_SHADER }; GLint ok = 0;
    for (int i = 0; i < 2; i++) { GLuint s = glCreateShader(k[i]); glShaderSource(s, 1, &src[i], NULL); glCompileShader(s); glAttachShader(p, s); }
    glLinkProgram(p); glGetProgramiv(p, GL_LINK_STATUS, &ok); if (!ok) { printf("  FAIL link\n"); bad++; } return p;
}
static GLuint tex(GLenum target, GLenum fmt, int w, const void *px) {
    GLuint t; glGenTextures(1, &t); glBindTexture(target, t); glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(target, 0, fmt, w, w, 0, GL_RGBA, GL_UNSIGNED_BYTE, px); return t;
}
static void into(GLenum target, GLuint t) { glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, target, t, 0); if (glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT) != GL_FRAMEBUFFER_COMPLETE_EXT) { printf("  FAIL framebuffer\n"); bad++; } }
static void full(void) { glBegin(GL_TRIANGLES); glVertex2f(-1, -1); glVertex2f(3, -1); glVertex2f(-1, 3); glEnd(); }
static IOSurfaceRef surface(unsigned fmt, int bpp) { return IOSurfaceCreate((CFDictionaryRef)@{ (id)kIOSurfaceWidth: @(W), (id)kIOSurfaceHeight: @(W), (id)kIOSurfaceBytesPerElement: @(bpp), (id)kIOSurfacePixelFormat: @(fmt) }); }
static void draw(CGLContextObj c) {
    GLuint f; glGenFramebuffersEXT(1, &f); glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, f); glViewport(0, 0, W, W);
    into(GL_TEXTURE_2D, tex(GL_TEXTURE_2D, GL_RGBA8, W, NULL)); glBindTexture(GL_TEXTURE_2D, 0);
    glClearColor(1, .5, 0, 1); glClear(GL_COLOR_BUFFER_BIT); check("clear", 9, 9, 255, 128, 0);
    glColor4f(0, 0, 1, 1); glBegin(GL_TRIANGLES); glVertex2f(-1, -1); glVertex2f(1, -1); glVertex2f(-1, 1); glEnd();
    check("triangle, lower left", 50, 200, 0, 0, 255); check("triangle, upper right stays", 500, 300, 255, 128, 0);
    unsigned char a[16], b[16]; for (int i = 0; i < 4; i++) { memcpy(a + 4 * i, "\x0a\xc8\x1e\xff", 4); memcpy(b + 4 * i, "\x50\x64\xf0\xff", 4); }
    GLuint src = tex(GL_TEXTURE_2D, GL_RGBA8, 2, a);
    GLuint pt = prog("varying vec2 c; void main() { gl_Position = gl_Vertex; c = gl_Vertex.xy * .5 + .5; }", "uniform sampler2D s; varying vec2 c; void main() { gl_FragColor = texture2D(s, c).bgra; }");
    glUseProgram(pt); full(); check("texture", 300, 200, 30, 200, 10);
    // the first draw must still see the old texture, the second the new one
    glScissor(0, 0, W / 2, W); glEnable(GL_SCISSOR_TEST); full(); glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 2, 2, GL_RGBA, GL_UNSIGNED_BYTE, b); glScissor(W / 2, 0, W / 2, W); full(); glDisable(GL_SCISSOR_TEST);
    check("before a texture update", 50, 200, 30, 200, 10); check("after a texture update", 400, 200, 240, 100, 80);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 2, 2, GL_RGBA, GL_UNSIGNED_BYTE, a);
    GLuint pu = prog("uniform vec4 k; void main() { gl_Position = vec4(gl_Vertex.xy * k.x, 0., 1.); }", "uniform vec4 col; void main() { gl_FragColor = col; }");
    glUseProgram(pu); glUniform4f(glGetUniformLocation(pu, "k"), .5, 0, 0, 0); glUniform4f(glGetUniformLocation(pu, "col"), 1, 0, 1, .5);
    glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); glBegin(GL_QUADS); glVertex2f(-1, -1); glVertex2f(1, -1); glVertex2f(1, 1); glVertex2f(-1, 1); glEnd(); glDisable(GL_BLEND);
    check("blended quad", 200, 200, 143, 100, 133); check("outside the quad", 20, 200, 30, 200, 10);
    glUniform4f(glGetUniformLocation(pu, "col"), 0, 1, 1, 1); float v[] = { -1,-1, 1,-1, -1,1, 1,1 }; glEnableClientState(GL_VERTEX_ARRAY); glVertexPointer(2, GL_FLOAT, 0, v); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); glDisableClientState(GL_VERTEX_ARRAY);
    check("strip from an array", 300, 300, 0, 255, 255);
    unsigned char big[64]; for (int i = 0; i < 16; i++) memcpy(big + 4 * i, a, 4); tex(GL_TEXTURE_RECTANGLE_ARB, GL_RGBA16F_ARB, 4, big);
    GLuint pr = prog("varying vec2 c; void main() { gl_Position = gl_Vertex; c = gl_Vertex.xy * 2. + 2.; }", "#extension GL_ARB_texture_rectangle : enable\nuniform sampler2DRect s; varying vec2 c; void main() { gl_FragColor = texture2DRect(s, c).bgra; }");
    glUseProgram(pr); full(); check("rectangle texture RGBA16F", 100, 400, 30, 200, 10);
    glUseProgram(pt); GLuint wide[2] = { tex(GL_TEXTURE_2D, GL_RGB10_A2, W, NULL), tex(GL_TEXTURE_2D, GL_RGBA16F_ARB, W, NULL) }; glBindTexture(GL_TEXTURE_2D, src);
    into(GL_TEXTURE_2D, wide[0]); full(); check("into RGB10_A2", 256, 200, 30, 200, 10); into(GL_TEXTURE_2D, wide[1]); full(); check("into RGBA16F", 256, 200, 30, 200, 10);
    // into IOSurfaces of the formats Photos wants, read by the CPU
    for (int i = 0; i < 2; i++) {
        IOSurfaceRef s = i ? surface('RGhA', 8) : surface('l10r', 4); GLuint t; glGenTextures(1, &t); glBindTexture(GL_TEXTURE_RECTANGLE_ARB, t);
        CGLError e = i ? CGLTexImageIOSurface2D(c, GL_TEXTURE_RECTANGLE_ARB, GL_RGBA16F_ARB, W, W, GL_RGBA, GL_HALF_FLOAT_ARB, s, 0) : CGLTexImageIOSurface2D(c, GL_TEXTURE_RECTANGLE_ARB, GL_RGB10_A2, W, W, GL_BGRA, GL_UNSIGNED_INT_2_10_10_10_REV, s, 0);
        if (e) { printf("  FAIL IOSurface %s: error %d\n", i ? "RGBA16F" : "RGB10_A2", e); bad++; continue; }
        glBindTexture(GL_TEXTURE_2D, src); into(GL_TEXTURE_RECTANGLE_ARB, t); full(); glFinish(); IOSurfaceLock(s, kIOSurfaceLockReadOnly, NULL);
        char *p = (char *)IOSurfaceGetBaseAddress(s) + 100 * IOSurfaceGetBytesPerRow(s) + 100 * (i ? 8 : 4);
        if (i) { __fp16 *h = (void *)p; int q[3] = { h[0] * 255 + .5, h[1] * 255 + .5, h[2] * 255 + .5 }; want("IOSurface RGBA16F", q, 30, 200, 10, 3); }
        else { unsigned x = *(unsigned *)p; int q[3] = { x >> 20 & 1023, x >> 10 & 1023, x & 1023 }; want("IOSurface RGB10_A2", q, 120, 802, 40, 5); }
        IOSurfaceUnlock(s, kIOSurfaceLockReadOnly, NULL);
    }
    into(GL_TEXTURE_2D, wide[1]); glFinish(); double t0 = CFAbsoluteTimeGetCurrent(); for (int i = 0; i < 200; i++) { full(); if (i % 10 == 9) glFlush(); } glFinish();
    printf("  200 full draws of %dx%d RGBA16F: %.1f ms, last error 0x%x\n", W, W, (CFAbsoluteTimeGetCurrent() - t0) * 1000, glGetError());
}
int main(void) {
    @autoreleasepool {
        setvbuf(stdout, NULL, _IONBF, 0); alarm(30);
        signal(SIGABRT, crashed); signal(SIGSEGV, crashed); signal(SIGBUS, crashed); signal(SIGILL, crashed); signal(SIGALRM, crashed); signal(SIGFPE, crashed);
        CGLPixelFormatAttribute a[] = { kCGLPFAAccelerated, 0 }; CGLPixelFormatObj pf = NULL; CGLContextObj c = NULL; GLint k = 0;
        CGLChoosePixelFormat(a, &pf, &k); if (pf) CGLCreateContext(pf, NULL, &c); if (!c) { printf("FAIL no accelerated OpenGL\n"); return 1; }
        CGLSetCurrentContext(c); printf("%s / %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));
        for (uint32_t i = 0; i < _dyld_image_count(); i++) if (strstr(_dyld_get_image_name(i), "IrisXeMTLDriver")) printf("DRIVER %s\n", strstr(_dyld_get_image_name(i), "/Library/GPUBundles") ? "installed" : "trial copy");
        draw(c); CGLSetCurrentContext(NULL); CGLDestroyContext(c); printf("%s\n", bad ? "FAIL" : "PASS");
    }
    return bad != 0;
}
