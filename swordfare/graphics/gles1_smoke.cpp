#include "Gles1Context.h"
#include <array>
#include <cstdio>

int main(int argc, char**) {
    const unsigned requested = argc > 1 ? 4 : 0;
    std::string error;
    auto ctx = swordfare::Gles1Context::Create(swordfare::Gles1Context::DisplayMode::WindowedPreset, 64, 64, false, error, requested);
    if (!ctx) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    std::printf("Version: %s; renderer: %s\n", ctx->Version().c_str(), ctx->Renderer().c_str());
#define GL_LOAD(type, name) auto name = reinterpret_cast<type>(ctx->GetProcAddress(#name)); if (!name) return 2
    GL_LOAD(void (*)(int,int,int,int), glViewport);
    GL_LOAD(void (*)(float,float,float,float), glClearColor);
    GL_LOAD(void (*)(unsigned), glClear);
    GL_LOAD(void (*)(unsigned), glMatrixMode);
    GL_LOAD(void (*)(), glLoadIdentity);
    GL_LOAD(void (*)(float,float,float,float), glColor4f);
    GL_LOAD(void (*)(unsigned), glEnableClientState);
    GL_LOAD(void (*)(unsigned), glDisableClientState);
    GL_LOAD(void (*)(int,unsigned,int,const void*), glVertexPointer);
    GL_LOAD(void (*)(unsigned,int,int), glDrawArrays);
    GL_LOAD(void (*)(int,int,int,int,unsigned,unsigned,void*), glReadPixels);
    GL_LOAD(unsigned (*)(), glGetError);
    GL_LOAD(void (*)(unsigned,int*), glGetIntegerv);

    if (ctx->GetProcAddress("eglGetProcAddress")) return 3;
    static const char* const vanilla_imports[] = {
#include "vanilla-gles-imports.inc"
    };
    for (const auto* name : vanilla_imports) {
        if (!ctx->GetProcAddress(name)) {
            std::fprintf(stderr,"Missing native GLES import %s\n",name);
            return 3;
        }
    }
    int depth=0, stencil=0;
    glGetIntegerv(0x0d56,&depth); // GL_DEPTH_BITS
    glGetIntegerv(0x0d57,&stencil); // GL_STENCIL_BITS
    std::printf("Native lookup: %zu GLES imports; depth=%d, stencil=%d; OES FBO=%d; PVRTC=%d\n",
        sizeof(vanilla_imports)/sizeof(*vanilla_imports), depth, stencil,
        SDL_GL_ExtensionSupported("GL_OES_framebuffer_object"),
        SDL_GL_ExtensionSupported("GL_IMG_texture_compression_pvrtc"));
    if (depth < 16 || stencil < 8) return 3;
    std::array<float,6> verts{{-.75f,-.75f,.75f,-.75f,0.f,.75f}};
    glViewport(0,0,64,64);
    glClearColor(1.f,0.f,0.f,1.f);
    glClear(0x4000); // GL_COLOR_BUFFER_BIT
    glMatrixMode(0x1701); // GL_PROJECTION
    glLoadIdentity();
    glMatrixMode(0x1700); // GL_MODELVIEW
    glLoadIdentity();
    glColor4f(0.f,1.f,0.f,1.f);
    glEnableClientState(0x8074); // GL_VERTEX_ARRAY
    glVertexPointer(2,0x1406,0,verts.data()); // GL_FLOAT
    glDrawArrays(0x0004,0,3); // GL_TRIANGLES
    glDisableClientState(0x8074);
    std::array<unsigned char,4> inner{}, outer{};
    glReadPixels(32,32,1,1,0x1908,0x1401,inner.data()); // GL_RGBA, GL_UNSIGNED_BYTE
    glReadPixels(2,2,1,1,0x1908,0x1401,outer.data());
    int actual = -1;
    glGetIntegerv(0x80A9, &actual); // GL_SAMPLES
    if (actual != ctx->Samples() || (!requested && actual != 0)) return 9;
    std::array<unsigned char, 64*64*4> pixels{};
    glReadPixels(0,0,64,64,0x1908,0x1401,pixels.data());
    unsigned blended = 0;
    for (std::size_t i = 0; i < pixels.size(); i += 4)
        if (pixels[i] > 20 && pixels[i] < 235 && pixels[i+1] > 20 && pixels[i+1] < 235)
            ++blended;
    std::printf("Default surface: requested %u, actual %d samples; blended edge pixels %u\n",
                requested, actual, blended);
    if ((actual == 0 && blended != 0) || (actual > 1 && blended == 0)) return 10;
    if (const auto e = glGetError()) {
        std::fprintf(stderr,"GL error 0x%x\n",e);
        return 4;
    }
    if (!(inner[1]>230 && inner[0]<20 && outer[0]>230 && outer[1]<20)) {
        std::fprintf(stderr,"Unexpected pixels: inside %u,%u,outside %u,%u\n",
            inner[0],inner[1],outer[0],outer[1]);
        return 5;
    }
    if (SDL_GL_ExtensionSupported("GL_OES_framebuffer_object")) {
        GL_LOAD(void (*)(int,unsigned*), glGenTextures);
        GL_LOAD(void (*)(unsigned,unsigned), glBindTexture);
        GL_LOAD(void (*)(unsigned,int,int,int,int,int,unsigned,unsigned,const void*), glTexImage2D);
        GL_LOAD(void (*)(unsigned,unsigned,int), glTexParameteri);
        GL_LOAD(void (*)(int,const unsigned*), glDeleteTextures);
        GL_LOAD(void (*)(int,unsigned*), glGenFramebuffersOES);
        GL_LOAD(void (*)(unsigned,unsigned), glBindFramebufferOES);
        GL_LOAD(void (*)(unsigned,unsigned,unsigned,unsigned,int), glFramebufferTexture2DOES);
        GL_LOAD(unsigned (*)(unsigned), glCheckFramebufferStatusOES);
        GL_LOAD(void (*)(int,const unsigned*), glDeleteFramebuffersOES);
        unsigned tex=0, fbo=0;
        glGenTextures(1,&tex);
        glBindTexture(0x0de1,tex); // GL_TEXTURE_2D
        glTexImage2D(0x0de1,0,0x1908,16,16,0,0x1908,0x1401,nullptr);
        glTexParameteri(0x0de1,0x2801,0x2600); // GL_TEXTURE_MIN_FILTER / GL_NEAREST
        glGenFramebuffersOES(1,&fbo);
        glBindFramebufferOES(0x8d40,fbo); // GL_FRAMEBUFFER_OES
        glFramebufferTexture2DOES(0x8d40,0x8ce0,0x0de1,tex,0); // GL_COLOR_ATTACHMENT0_OES
        if (glCheckFramebufferStatusOES(0x8d40)!=0x8cd5) return 7; // GL_FRAMEBUFFER_COMPLETE_OES
        glClearColor(1.f,1.f,0.f,1.f);
        glClear(0x4000);
        std::array<unsigned char,4> fbo_pixel{};
        glReadPixels(8,8,1,1,0x1908,0x1401,fbo_pixel.data());
        glBindFramebufferOES(0x8d40,0);
        glDeleteFramebuffersOES(1,&fbo);
        glDeleteTextures(1,&tex);
        if (glGetError()!=0 || fbo_pixel[0]<230 || fbo_pixel[1]<230 || fbo_pixel[2]>20) return 8;
        std::puts("OES framebuffer texture upload, clear and readback verified");
    }
#undef GL_LOAD
    if (!ctx->Swap(error)) {
        std::fprintf(stderr,"%s\n",error.c_str());
        return 6;
    }
    return 0;
}
