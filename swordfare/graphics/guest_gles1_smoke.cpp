#include "Gles1Context.h"
#include "GuestGles1.h"
#include "../cpu/guest_machine.h"
#include <GLES/gl.h>
#include <array>
#include <cstdio>
#include <cstring>

using swordfare::cpu::GuestMachine;
using swordfare::cpu::CallStatus;
using swordfare::graphics::GuestGles1;
namespace {
constexpr uint64_t code=0x10000, arena=0x20000, stack=0x30000, strings=0x40000;
constexpr uint64_t top=stack+0xff0;
bool checked(bool ok,const char* label) {
    if(!ok) std::fprintf(stderr,"Failed: %s\n",label);
    return ok;
}
}
int main() {
    std::string error;
    auto ctx=swordfare::Gles1Context::Create(64,64,false,error);
    if(!ctx) { std::fprintf(stderr,"%s\n",error.c_str()); return 1; }
    GuestMachine guest;
    // tail branch to the guest import gate designated by x9; normal LR is untouched.
    const uint32_t br_x9=0xd61f0120;
    if(!checked(guest.map_region(arena,0x1000,{true,true,false}) &&
       guest.map_region(stack,0x1000,{true,true,false}) && guest.configure_thread(top),"maps")) return 2;
    GuestGles1 bridge(*ctx,strings);
    if(!checked(bridge.Initialize(guest),"read-only string pool")) return 3;

    // Synthetic router sets the selected gate in x9, as a guest dynamic thunk
    // would, then issues an actual guest A64 BR instruction.
    constexpr auto route=GuestMachine::import_begin;
    const char* active=nullptr;
    std::array<float,4> fp{};
    if(!guest.bind_import(route,[&](GuestMachine& current) {
        return bridge.Dispatch(active,current);
    })) return 4;

    // The FP test entry uses A64 FMOV s0,w4 ... s3,w7. The other
    // entry starts at LDR x9, literal; BR x9; .quad gate.
    const std::array<uint32_t,8> stub{0x1e270080,0x1e2700a1,0x1e2700c2,0x1e2700e3,
        0x58000049,br_x9,uint32_t(route),uint32_t(route>>32)};
    if(!guest.map_region(code,32,{true,false,true},reinterpret_cast<const uint8_t*>(stub.data()),32)) return 4;
    auto run=[&](const char* name,std::array<uint64_t,8> args = {}) {
        active=name;
        const bool useFp = !std::strcmp(name,"glColor4f") || !std::strcmp(name,"glClearColor");
        if(useFp) {
            for(size_t i=0;i<fp.size();++i) {
                uint32_t bits=0;
                std::memcpy(&bits,&fp[i],sizeof(bits));
                args[4+i]=bits;
            }
        }
        return guest.call(code+(useFp ? 0 : 16),args);
    };
    auto call=[&](const char* name,std::array<uint64_t,8> args = {}) {
        return checked(run(name,args).status==CallStatus::returned,name);
    };
    auto readPixels=reinterpret_cast<decltype(&glReadPixels)>(ctx->GetProcAddress("glReadPixels"));
    auto getError=reinterpret_cast<decltype(&glGetError)>(ctx->GetProcAddress("glGetError"));
    if(!readPixels || !getError) return 4;
    auto verifyPixels=[&]() {
        std::array<GLubyte,4> center{}, corner{};
        readPixels(32,32,1,1,GL_RGBA,GL_UNSIGNED_BYTE,center.data());
        readPixels(1,1,1,1,GL_RGBA,GL_UNSIGNED_BYTE,corner.data());
        return checked(center[1]>230 && center[0]<10 && corner[0]>230 && corner[1]<10 &&
            getError()==GL_NO_ERROR,"native framebuffer/readback");
    };
    const std::array<GLfloat,8> vertices{{0.f,0.f,-.75f,-.75f,.75f,-.75f,0.f,.75f}};
    const std::array<GLushort,3> indices{{1,2,3}};
    if(!guest.write(arena,vertices.data(),sizeof(vertices)) ||
       !guest.write(arena+128,indices.data(),sizeof(indices))) return 4;
    auto version=run("glGetString",{GL_VERSION});
    char versionHead[9]{};
    if(!checked(version.status==CallStatus::returned && version.value>=strings &&
       guest.read(version.value,versionHead,9) && !std::memcmp(versionHead,"OpenGL ES",9) &&
       !guest.write(version.value,"bad",4),"guest string value, immutable") ||
       !call("glViewport",{0,0,64,64}) || !call("glGetIntegerv",{GL_VIEWPORT,arena+192})) return 5;
    std::array<GLint,4> p{};
    if(!checked(guest.read(arena+192,p.data(),sizeof(p))&&p[2]==64&&p[3]==64,"viewport copy back")) return 5;
    if(!checked(run("glGetIntegerv",{GL_VIEWPORT,strings}).status==CallStatus::import_failed,
                "reject write to read-only guest memory")) return 5;

    fp={1.f,0.f,0.f,1.f};
    if(!call("glClearColor") || !call("glClear",{GL_COLOR_BUFFER_BIT})) return 5;
    fp={0.f,1.f,0.f,1.f};
    if(!call("glColor4f") || !call("glEnableClientState",{GL_VERTEX_ARRAY}) ||
       !call("glVertexPointer",{2,GL_FLOAT,0,arena}) ||
       !call("glDrawArrays",{GL_TRIANGLES,1,3}) || !verifyPixels()) return 6;
    if(!call("glClear",{GL_COLOR_BUFFER_BIT}) || !call("glDrawElements",{GL_TRIANGLES,3,GL_UNSIGNED_SHORT,arena+128})
        || !verifyPixels()) return 7;

    if(!call("glGenBuffers",{2,arena+256})) return 8;
    std::array<GLuint,2> ids{};
    if(!guest.read(arena+256,ids.data(),sizeof(ids))) return 8;
    if(!call("glBindBuffer",{GL_ARRAY_BUFFER,ids[0]}) ||
       !call("glBufferData",{GL_ARRAY_BUFFER,sizeof(vertices),arena,GL_STATIC_DRAW}) ||
       !call("glVertexPointer",{2,GL_FLOAT,0,0}) ||
       !call("glBindBuffer",{GL_ARRAY_BUFFER,0}) ||
       !call("glBindBuffer",{GL_ELEMENT_ARRAY_BUFFER,ids[1]}) ||
       !call("glBufferData",{GL_ELEMENT_ARRAY_BUFFER,sizeof(indices),arena+128,GL_STATIC_DRAW}) ||
       !call("glClear",{GL_COLOR_BUFFER_BIT}) ||
       !call("glDrawElements",{GL_TRIANGLES,3,GL_UNSIGNED_SHORT,0}) || !verifyPixels()) return 8;
    if(!call("glVertexPointer",{2,GL_FLOAT,0,arena}) ||
        !checked(run("glDrawElements",{GL_TRIANGLES,3,GL_UNSIGNED_SHORT,0}).status==CallStatus::import_failed,
                 "mixed client arrays with EBO explicitly rejected") ||
        !call("glBindBuffer",{GL_ELEMENT_ARRAY_BUFFER,0}) ||
        !call("glVertexPointer",{2,GL_FLOAT,0,0}) ||
        !checked(run("glDrawArrays",{GL_TRIANGLES,1,3}).status==CallStatus::import_failed,
                  "reject null guest pointer even with nonzero first vertex")) return 9;

    const uint64_t rgba=arena+320;
    const std::array<uint8_t,4> rgbaData{31,63,127,255};
    if(!guest.write(top,&rgba,8) || !guest.write(rgba,rgbaData.data(),rgbaData.size()) ||
       !call("glGenTextures",{1,arena+340})) return 10;
    GLuint texture=0;
    if(!guest.read(arena+340,&texture,sizeof(texture)) ||
       !call("glBindTexture",{GL_TEXTURE_2D,texture}) ||
       !call("glTexImage2D",{GL_TEXTURE_2D,0,GL_RGBA,1,1,0,GL_RGBA,GL_UNSIGNED_BYTE}) ||
       !checked(getError()==GL_NO_ERROR,"glTexImage2D stack-based ninth argument")) return 10;
    if (!checked(bridge.Available("glGenFramebuffersOES"),"guest framebuffer entry available")) return 10;
    GLuint fb=0,binding=0;
    std::array<std::uint8_t,4> readback{};
    if (!call("glGenFramebuffersOES",{1,arena+344}) || !guest.read(arena+344,&fb,sizeof fb) || !fb ||
        !call("glBindFramebufferOES",{0x8d40,fb}) ||
        !call("glFramebufferTexture2DOES",{0x8d40,0x8ce0,GL_TEXTURE_2D,texture,0}) ||
        !checked(run("glCheckFramebufferStatusOES",{0x8d40}).value==0x8cd5,"guest FBO complete") ||
        !call("glGetIntegerv",{0x8ca6,arena+348}) || !guest.read(arena+348,&binding,sizeof binding) ||
        !checked(binding==fb,"guest FBO name roundtrip") ||
        !call("glReadPixels",{0,0,1,1,GL_RGBA,GL_UNSIGNED_BYTE,arena+352}) ||
        !guest.read(arena+352,readback.data(),readback.size()) ||
        !checked(readback==rgbaData,"guest FBO pixel readback") ||
        !checked(run("glReadPixels",{0,0,1,1,GL_RGBA,GL_UNSIGNED_BYTE,strings}).status==CallStatus::import_failed,
                 "frame readback is bounded to writable guest memory") ||
        !call("glDeleteFramebuffersOES",{1,arena+344}) ||
        !call("glGetIntegerv",{0x8ca6,arena+348}) || !guest.read(arena+348,&binding,sizeof binding) ||
        !checked(binding==0,"deletion restores the guest default framebuffer")) return 10;
    std::array<std::uint8_t,16> padded{};
    padded.fill(0xee);
    if (!guest.write(arena+540,padded.data(),padded.size()) ||
        !call("glPixelStorei",{GL_PACK_ALIGNMENT,8}) ||
        !call("glReadPixels",{1,1,1,2,GL_RGBA,GL_UNSIGNED_BYTE,arena+540}) ||
        !guest.read(arena+540,padded.data(),padded.size()) ||
        !checked(padded[4]==0xee && padded[7]==0xee && padded[8]!=0xee && padded[12]==0xee,
                 "readback preserves guest pack padding") ||
        !call("glPixelStorei",{GL_PACK_ALIGNMENT,4})) return 10;
    const uint64_t bad=0x90000;
    if(!guest.write(top,&bad,8) ||
       !checked(run("glTexImage2D",{GL_TEXTURE_2D,0,GL_RGBA,1,1,0,GL_RGBA,GL_UNSIGNED_BYTE}).status
           ==CallStatus::import_failed,"reject unmapped ninth argument pointer")) return 10;
    const auto invalidString=run("glGetString",{0xffff});
    if(!checked(invalidString.status==CallStatus::returned && !invalidString.value &&
                run("glGetError").value==GL_INVALID_ENUM && run("glGetError").value==GL_NO_ERROR,
                "invalid string query sets and consumes GL_INVALID_ENUM")) return 11;

    const std::array<GLfloat,4> half{{.5f,.5f,.5f,.5f}};
    if(!guest.write(arena+360,half.data(),sizeof(half))) return 11;
    fp={1.f,0.f,0.f,1.f};
    if(!call("glColor4f") || !call("glVertexPointer",{2,GL_FLOAT,0,arena}) ||
       !call("glClear",{GL_COLOR_BUFFER_BIT}) || !call("glActiveTexture",{GL_TEXTURE1}) ||
       !call("glBindTexture",{GL_TEXTURE_2D,texture}) || !call("glEnable",{GL_TEXTURE_2D}) ||
       !call("glTexParameteri",{GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST}) ||
       !call("glTexParameteri",{GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST})) return 11;
    const std::array<std::array<GLenum,2>,7> combine{{
        {GL_TEXTURE_ENV_MODE,GL_COMBINE},
        {GL_COMBINE_RGB,GL_MODULATE},
        {GL_SRC0_RGB,GL_PREVIOUS}, {GL_SRC1_RGB,GL_CONSTANT},
        {GL_COMBINE_ALPHA,GL_MODULATE},
        {GL_SRC0_ALPHA,GL_PREVIOUS}, {GL_SRC1_ALPHA,GL_CONSTANT},
    }};
    for(const auto& kv:combine)
        if(!call("glTexEnvi",{GL_TEXTURE_ENV,kv[0],kv[1]})) return 11;
    if(!call("glTexEnvfv",{GL_TEXTURE_ENV,GL_TEXTURE_ENV_COLOR,arena+360}) ||
       !call("glActiveTexture",{GL_TEXTURE0}) || !call("glDrawArrays",{GL_TRIANGLES,1,3})) return 11;
    std::array<GLubyte,4> combined{};
    readPixels(32,32,1,1,GL_RGBA,GL_UNSIGNED_BYTE,combined.data());
    if(!checked(combined[0]>=126 && combined[0]<=129 && combined[1]==0 && combined[2]==0 &&
                getError()==GL_NO_ERROR,"legacy second-unit texture combine modulates primary RGB"))
        return 11;
    std::printf("A64 guest GLES passed: %s; immutable guest strings, float registers, client & GPU arrays, indexed draws, texture stack argument and invalid-memory guards.\n",ctx->Renderer().c_str());
}
