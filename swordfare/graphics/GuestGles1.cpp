#include "GuestGles1.h"
#include "Etc1.h"
#include "Gles1Context.h"
#include "../cpu/guest_machine.h"
#include <GLES/gl.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <map>
#include <utility>
#include <vector>

namespace swordfare::graphics {
namespace {
using cpu::GuestMachine;
using Address = GuestMachine::Address;
constexpr size_t limit = 16 * 1024 * 1024;
constexpr size_t stringSpace = 65536;
constexpr const char* core[] = {
#include "vanilla-gles-imports.inc"
};
template<class T> T arg(GuestMachine& g, size_t i) { return static_cast<T>(g.read_register(i)); }
float fp(GuestMachine& g, size_t i) {
    auto bits = g.read_float_bits(i);
    float f;
    std::memcpy(&f, &bits, sizeof(f));
    return f;
}
bool read(GuestMachine& g, Address p, void* out, size_t n) {
    return n == 0 || (p && p <= UINT64_MAX-n && g.read(p, out, n));
}
bool write(GuestMachine& g, Address p, const void* data, size_t n) {
    return n == 0 || (p && p <= UINT64_MAX-n && g.can_write(p,n) && g.write(p,data,n));
}
size_t width(GLenum type) {
    switch(type) {
        case GL_BYTE: case GL_UNSIGNED_BYTE: return 1;
        case GL_SHORT: case GL_UNSIGNED_SHORT: return 2;
        case GL_FIXED: case GL_FLOAT: return 4;
        default: return 0;
    }
}
unsigned params(GLenum name) {
    switch (name) {
        case GL_AMBIENT: case GL_DIFFUSE: case GL_SPECULAR: case GL_EMISSION:
        case GL_AMBIENT_AND_DIFFUSE: case GL_POSITION: case GL_LIGHT_MODEL_AMBIENT:
        case GL_TEXTURE_ENV_COLOR: return 4;
        case GL_SPOT_DIRECTION: return 3;
        default: return 1;
    }
}
unsigned getParams(GLenum name) {
    switch(name) {
        case GL_COMPRESSED_TEXTURE_FORMATS: return 0; // dynamically sized
        case GL_VIEWPORT: case GL_SCISSOR_BOX: case GL_COLOR_WRITEMASK:
        case GL_COLOR_CLEAR_VALUE: case GL_CURRENT_COLOR: case GL_CURRENT_TEXTURE_COORDS:
        case GL_FOG_COLOR: case GL_LIGHT_MODEL_AMBIENT: return 4;
        case GL_CURRENT_NORMAL: case GL_POINT_DISTANCE_ATTENUATION: return 3;
        case GL_MAX_VIEWPORT_DIMS: case GL_ALIASED_POINT_SIZE_RANGE:
        case GL_ALIASED_LINE_WIDTH_RANGE: case GL_DEPTH_RANGE:
        case GL_SMOOTH_POINT_SIZE_RANGE: case GL_SMOOTH_LINE_WIDTH_RANGE: return 2;
        case GL_MODELVIEW_MATRIX: case GL_PROJECTION_MATRIX: case GL_TEXTURE_MATRIX: return 16;
        default: return 1;
    }
}
}
struct GuestGles1::Impl {
    struct Client {
        const char* fn = nullptr;
        GLenum state = 0;
        GLint n = 0;
        GLenum type = 0;
        GLsizei stride = 0;
        Address ptr = 0;
        GLuint vbo = 0;
        bool enabled = false;
        std::vector<unsigned char> backing;
    };
    explicit Impl(Gles1Context& c, Address s) : ctx(c), str(s) {
        a[0].fn="glVertexPointer"; a[0].state=GL_VERTEX_ARRAY;
        a[1].fn="glNormalPointer"; a[1].state=GL_NORMAL_ARRAY;
        a[2].fn="glColorPointer"; a[2].state=GL_COLOR_ARRAY;
        for (size_t i=3;i<a.size();++i) { a[i].fn="glTexCoordPointer"; a[i].state=GL_TEXTURE_COORD_ARRAY; }
    }
    Gles1Context& ctx;
    Address str;
    std::map<GLenum, Address> strings;
    GLuint array = 0, elements = 0;
    unsigned tex = 0;
    size_t unpack = 4;
    std::map<GLuint,GLuint> framebuffers;
    GLuint next_fb=1,guest_fb=0;

    template<class F> F framebuffer_proc(const std::string& base) const {
        if (ctx.DesktopCompatibility()) return proc<F>(base.c_str());
        return proc<F>((base+"OES").c_str());
    }
    std::array<Client, 11> a;
    std::array<std::vector<unsigned char>, 11> updated;
    template<class F> F proc(const char* name) const {
        return reinterpret_cast<F>(ctx.GetProcAddress(name));
    }
    template<class F, class... A> bool call(const char* name, A... args) const {
        auto p = proc<F>(name);
        if (!p) return false;
        p(args...);
        return true;
    }
    Client* client(GLenum state) {
        if (state==GL_TEXTURE_COORD_ARRAY) return &a[3+tex];
        for (size_t i=0;i<3;++i) if(a[i].state==state) return &a[i];
        return nullptr;
    }
    bool bind(GLenum target, GLuint id) const {
        return call<decltype(&glBindBuffer)>("glBindBuffer",target,id);
    }
    bool active(unsigned t) const {
        return call<decltype(&glClientActiveTexture)>("glClientActiveTexture",GL_TEXTURE0+t);
    }
    bool pointer(Client& c, const GLvoid* p) {
        if (c.state==GL_NORMAL_ARRAY)
            return call<decltype(&glNormalPointer)>(c.fn,c.type,c.stride,p);
        return call<decltype(&glVertexPointer)>(c.fn,c.n,c.type,c.stride,p);
    }
    bool stage(GuestMachine& g, size_t first, size_t last) {
        // Allocate/copy all client-side ranges before changing any native pointer.
        // Keep the first index unchanged so a mix of VBO and CPU arrays works.
        size_t total=0;
        bool clientMemory=false;
        for(size_t i=0;i<a.size();++i) {
            const Client& c=a[i];
            if(!c.enabled || c.vbo) continue;
            clientMemory=true;
            const auto w=width(c.type)*size_t(c.n);
            const auto step=c.stride ? size_t(c.stride) : w;
            if(!w || !step || last>(limit-w)/step) return false;
            const auto offset=first*step, end=last*step+w;
            if(end>limit-total || !c.ptr || c.ptr>UINT64_MAX-offset) return false;
            total+=end;
            updated[i].resize(end);
            if(!read(g,c.ptr+offset,updated[i].data()+offset,end-offset)) return false;
        }
        if(!clientMemory) return true;
        bool ok=true;
        for(size_t i=0;i<a.size() && ok;++i) {
            auto& c=a[i];
            if(!c.enabled || c.vbo) continue;
            if(i>=3 && !active(unsigned(i-3))) { ok=false; break; }
            if(!bind(GL_ARRAY_BUFFER,0)) { ok=false; break; }
            c.backing.swap(updated[i]);
            if(!pointer(c,c.backing.data())) {
                c.backing.swap(updated[i]);
                ok=false;
            }
        }
        const bool bound=bind(GL_ARRAY_BUFFER,array);
        const bool selected=active(tex);
        return ok && bound && selected;
    }
    bool dispatch(const std::string& n, GuestMachine& g) {
        const char* name=n.c_str();
#define U(i) arg<GLuint>(g,i)
#define I(i) arg<GLint>(g,i)
#define B(i) arg<GLboolean>(g,i)
#define F(i) fp(g,i)
#define P(i) g.read_register(i)
#define GL(name_,...) if(n==#name_) return call<decltype(&name_)>(name, __VA_ARGS__)
        GL(glActiveTexture,U(0)); GL(glBindTexture,U(0),U(1)); GL(glBlendFunc,U(0),U(1));
        GL(glClear,U(0)); GL(glClearColor,F(0),F(1),F(2),F(3));
        if (n=="glClearDepthf") {
            if (ctx.DesktopCompatibility())
                return call<void(GL_APIENTRY*)(double)>("glClearDepth",static_cast<double>(F(0)));
            return call<decltype(&glClearDepthf)>(name,F(0));
        }
        GL(glClearStencil,I(0)); GL(glColor4f,F(0),F(1),F(2),F(3));
        GL(glColor4ub,B(0),B(1),B(2),B(3)); GL(glColorMask,B(0),B(1),B(2),B(3));
        GL(glCullFace,U(0)); GL(glDepthFunc,U(0)); GL(glDepthMask,B(0));
        GL(glDisable,U(0)); GL(glEnable,U(0)); GL(glLightf,U(0),U(1),F(0));
        GL(glMatrixMode,U(0)); GL(glScalef,F(0),F(1),F(2)); GL(glTranslatef,F(0),F(1),F(2));
        GL(glScissor,I(0),I(1),I(2),I(3)); GL(glViewport,I(0),I(1),I(2),I(3));
        GL(glStencilFunc,U(0),I(1),U(2)); GL(glStencilOp,U(0),U(1),U(2));
        GL(glTexEnvi,U(0),U(1),I(2)); GL(glTexParameteri,U(0),U(1),I(2));
        GL(glTexParameterf,U(0),U(1),F(0));
#undef GL
        if(n=="glFlush" || n=="glLoadIdentity" || n=="glPushMatrix" || n=="glPopMatrix")
            return call<void(GL_APIENTRY*)()>(name);
        if(n=="glClientActiveTexture") {
            if(U(0)<GL_TEXTURE0 || U(0)>=GL_TEXTURE0+a.size()-3) return false;
            const auto t=U(0)-GL_TEXTURE0;
            GLint units=0;
            if(!call<decltype(&glGetIntegerv)>("glGetIntegerv",GL_MAX_TEXTURE_UNITS,&units)
               || t>=unsigned(units)) return false;
            if(!active(t)) return false;
            tex=t; return true;
        }
        if(n=="glBindBuffer") {
            if(U(0)!=GL_ARRAY_BUFFER && U(0)!=GL_ELEMENT_ARRAY_BUFFER) return false;
            if(!bind(U(0),U(1))) return false;
            // GL can reject unknown names: mirror the actual host binding.
            GLint bound=0;
            if(!call<decltype(&glGetIntegerv)>("glGetIntegerv",
                U(0)==GL_ARRAY_BUFFER ? GL_ARRAY_BUFFER_BINDING : GL_ELEMENT_ARRAY_BUFFER_BINDING,
                &bound)) return false;
            (U(0)==GL_ARRAY_BUFFER ? array : elements)=GLuint(bound);
            return true;
        }
        if(n=="glEnableClientState" || n=="glDisableClientState") {
            auto* c=client(U(0));
            if(!c || !call<decltype(&glEnableClientState)>(name,U(0))) return false;
            c->enabled=n=="glEnableClientState"; return true;
        }
        if(n=="glVertexPointer" || n=="glColorPointer" || n=="glNormalPointer" || n=="glTexCoordPointer") {
            auto& c=n=="glVertexPointer" ? a[0] : n=="glNormalPointer" ? a[1] :
                    n=="glColorPointer" ? a[2] : a[3+tex];
            const bool normal=c.state==GL_NORMAL_ARRAY;
            const GLint count=normal ? 3 : I(0);
            const GLenum type=U(normal ? 0 : 1);
            const GLsizei stride=I(normal ? 1 : 2);
            if(count<2 || count>4 || !width(type) || stride<0) return false;
            if(c.state==GL_COLOR_ARRAY && (count!=4 || type==GL_BYTE || type==GL_SHORT || type==GL_UNSIGNED_SHORT))
                return false;
            if(c.state!=GL_COLOR_ARRAY && (type==GL_UNSIGNED_BYTE || type==GL_UNSIGNED_SHORT))
                return false;
            c.n=count; c.type=type; c.stride=stride; c.ptr=P(normal ? 2 : 3); c.vbo=array;
            if(array) return pointer(c,reinterpret_cast<const void*>(static_cast<uintptr_t>(c.ptr)));
            return true; // defer reading CPU vectors to draw
        }
        if(n=="glDrawArrays") {
            if(I(1)<0 || I(2)<0) return false;
            if(I(2) && !stage(g,size_t(I(1)),size_t(I(1))+size_t(I(2))-1)) return false;
            return call<decltype(&glDrawArrays)>(name,U(0),I(1),I(2));
        }
        if(n=="glDrawElements") {
            const GLsizei count=I(1);
            const GLenum type=U(2);
            if(count<0 || (type!=GL_UNSIGNED_BYTE && type!=GL_UNSIGNED_SHORT)) return false;
            if(elements) {
                if(count && std::any_of(a.begin(),a.end(),[](const Client& c){return c.enabled&&!c.vbo;}))
                    return false; // requires an EBO CPU shadow before reading client ranges
                return call<decltype(&glDrawElements)>(name,U(0),count,type,
                    reinterpret_cast<const void*>(static_cast<uintptr_t>(P(3))));
            }
            const auto sz=size_t(count)*width(type);
            if(sz>limit) return false;
            std::vector<unsigned char> indices(sz);
            if(!read(g,P(3),indices.data(),sz)) return false;
            unsigned lo=UINT32_MAX, hi=0;
            for(size_t i=0;i<sz;i+=width(type)) {
                unsigned v=indices[i];
                if(type==GL_UNSIGNED_SHORT) v|=unsigned(indices[i+1])<<8;
                lo=std::min(lo,v); hi=std::max(hi,v);
            }
            if(count && !stage(g,lo,hi)) return false;
            return call<decltype(&glDrawElements)>(name,U(0),count,type,indices.data());
        }
        if(n=="glBufferData" || n=="glBufferSubData") {
            const bool sub=n=="glBufferSubData";
            const auto bytes=arg<int64_t>(g,sub ? 2 : 1);
            const Address src=P(sub ? 3 : 2);
            if(bytes<0 || uint64_t(bytes)>limit || (sub && bytes && !src)) return false;
            std::vector<unsigned char> data(src ? size_t(bytes) : 0);
            if(!read(g,src,data.data(),data.size())) return false;
            if(sub) return call<decltype(&glBufferSubData)>(name,U(0),arg<GLintptr>(g,1),
                GLsizeiptr(bytes),src ? data.data() : nullptr);
            return call<decltype(&glBufferData)>(name,U(0),GLsizeiptr(bytes),
                src ? data.data() : nullptr,U(3));
        }
        if(n=="glDeleteBuffers" || n=="glDeleteTextures" || n=="glGenBuffers" || n=="glGenTextures") {
            if(I(0)<0 || size_t(I(0))>limit/sizeof(GLuint)) return false;
            std::vector<GLuint> ids(size_t(I(0)),0);
            const size_t bytes=ids.size()*sizeof(GLuint);
            if(n=="glGenBuffers" || n=="glGenTextures") {
                if(bytes && (!P(1)||!g.can_write(P(1),bytes))) return false;
                return call<decltype(&glGenBuffers)>(name,I(0),ids.data()) &&
                    write(g,P(1),ids.data(),bytes);
            }
            if(!read(g,P(1),ids.data(),bytes) ||
               !call<decltype(&glDeleteBuffers)>(name,I(0),ids.data())) return false;
            if(n=="glDeleteBuffers") {
                for(auto id:ids) {
                    if(array==id) array=0;
                    if(elements==id) elements=0;
                    // Driver owns the old captured buffer object. Do not rebind its
                    // numeric name or reinterpret its captured offset as guest RAM.
                }
            }
            return true;
        }
        if(n=="glIsEnabled") {
            auto fn=proc<decltype(&glIsEnabled)>(name);
            return fn && g.write_register(0,fn(U(0)));
        }
        if(n=="glGetError") {
            auto fn=proc<decltype(&glGetError)>(name);
            return fn && g.write_register(0,fn());
        }
        const auto fb_name=[&](const char* fn){return n==fn || n==std::string(fn)+"OES";};
        if (fb_name("glGenFramebuffers")) {
            const auto count=I(0);
            if (count<0 || count>64 || framebuffers.size()+count>256 || next_fb>UINT32_MAX-64) return false;
            if (!count) return true;
            if (!P(1) || !g.can_write(P(1),count*sizeof(GLuint))) return false;
            const auto fn=framebuffer_proc<void(*)(GLsizei,GLuint*)>("glGenFramebuffers");
            if (!fn) return false;
            std::array<GLuint,64> host{},ids{};
            fn(count,host.data());
            for (int i=0;i<count;++i) {
                if (host[i]) { ids[i]=next_fb++; framebuffers.emplace(ids[i],host[i]); }
            }
            return write(g,P(1),ids.data(),count*sizeof(GLuint));
        }
        if (fb_name("glBindFramebuffer")) {
            const auto fn=framebuffer_proc<void(*)(GLenum,GLuint)>("glBindFramebuffer");
            if (!fn || U(0)!=0x8d40) return false;
            const auto it=framebuffers.find(U(1));
            if (U(1) && it==framebuffers.end()) return false;
            fn(U(0),U(1)?it->second:ctx.GuestDefaultFramebuffer());
            guest_fb=U(1);return true;
        }
        if (fb_name("glFramebufferTexture2D")) {
            const auto fn=framebuffer_proc<void(*)(GLenum,GLenum,GLenum,GLuint,GLint)>("glFramebufferTexture2D");
            if (!fn || U(0)!=0x8d40 || !guest_fb) return false;
            fn(U(0),U(1),U(2),U(3),I(4));return true;
        }
        if (fb_name("glCheckFramebufferStatus")) {
            const auto fn=framebuffer_proc<GLenum(*)(GLenum)>("glCheckFramebufferStatus");
            return fn && U(0)==0x8d40 && g.write_register(0,fn(U(0)));
        }
        if (fb_name("glDeleteFramebuffers")) {
            const auto count=I(0);
            std::array<GLuint,64> ids{};
            const auto fn=framebuffer_proc<void(*)(GLsizei,const GLuint*)>("glDeleteFramebuffers");
            if (!fn || count<0 || count>64 || !read(g,P(1),ids.data(),count*sizeof(GLuint))) return false;
            for (int i=0;i<count;++i) {
                const auto it=framebuffers.find(ids[i]);
                if (it==framebuffers.end()) continue;
                if (guest_fb==ids[i]) {
                    const auto bind=framebuffer_proc<void(*)(GLenum,GLuint)>("glBindFramebuffer");
                    if (!bind) return false;
                    bind(0x8d40,ctx.GuestDefaultFramebuffer());guest_fb=0;
                }
                fn(1,&it->second);framebuffers.erase(it);
            }
            return true;
        }
        if (n=="glReadPixels") {
            if (I(2)<0 || I(3)<0 || U(4)!=GL_RGBA || U(5)!=GL_UNSIGNED_BYTE) return false;
            const auto row=std::uint64_t(U(2))*4, height=std::uint64_t(U(3));
            if (!row || !height) return true;
            if (row>limit || height>limit/row) return false;
            GLint alignment=0;
            if (!call<decltype(&glGetIntegerv)>("glGetIntegerv",GL_PACK_ALIGNMENT,&alignment) ||
                (alignment!=1 && alignment!=2 && alignment!=4 && alignment!=8)) return false;
            const auto stride=(row+alignment-1)&~std::uint64_t(alignment-1);
            const auto span=(height-1)*stride+row;
            if (span>limit || !P(6) || !g.can_write(P(6),span)) return false;
            // Use packed host staging, then copy only defined guest pixels.
            // Padding bytes are left intact, and no guest pointers cross GL.
            std::vector<std::uint8_t> pixels(row*height);
            if (!call<decltype(&glPixelStorei)>("glPixelStorei",GL_PACK_ALIGNMENT,1)) return false;
            const bool ok=call<decltype(&glReadPixels)>(name,I(0),I(1),I(2),I(3),U(4),U(5),pixels.data());
            const bool restored=call<decltype(&glPixelStorei)>("glPixelStorei",GL_PACK_ALIGNMENT,alignment);
            if (!ok || !restored) return false;
            if (stride==row) return write(g,P(6),pixels.data(),pixels.size());
            for (std::uint64_t i=0;i<height;++i)
                if (!write(g,P(6)+i*stride,pixels.data()+i*row,row)) return false;
            return true;
        }
        if(n=="glGetIntegerv") {
            if (U(0)==0x8ca6) return write(g,P(1),&guest_fb,sizeof guest_fb);
            unsigned count=getParams(U(0));
            if(!count) {
                GLint actual=0;
                if(!call<decltype(&glGetIntegerv)>(name,GL_NUM_COMPRESSED_TEXTURE_FORMATS,&actual)
                    || actual<0 || actual>4096) return false;
                count=unsigned(actual);
            }
            // At least 16 entries for fixed ES-CM states, plus bounded dynamic formats.
            std::vector<GLint> vals(std::max(16u,count));
            return call<decltype(&glGetIntegerv)>(name,U(0),vals.data()) &&
                   write(g,P(1),vals.data(),sizeof(GLint)*count);
        }
        if(n=="glGetString") {
            const auto key=U(0);
            if(key!=GL_VENDOR && key!=GL_RENDERER && key!=GL_EXTENSIONS && key!=GL_VERSION) {
                // Let GLES record GL_INVALID_ENUM, without exporting any native pointer.
                const auto getString=proc<decltype(&glGetString)>(name);
                if(!getString) return false;
                getString(key);
                return g.write_register(0,0);
            }
            const auto found=strings.find(key);
            if(!str || found==strings.end()) return false;
            return g.write_register(0,found->second);
        }
        if(n=="glLoadMatrixf" || n=="glLightModelfv" || n=="glLightfv" ||
           n=="glMaterialfv" || n=="glTexEnvfv") {
            GLfloat v[16]{};
            const bool matrix=n=="glLoadMatrixf", model=n=="glLightModelfv";
            const size_t count=matrix ? 16 : params(U(model ? 0 : 1));
            if(!read(g,P(matrix ? 0 : model ? 1 : 2),v,count*sizeof(GLfloat))) return false;
            if(matrix) return call<decltype(&glLoadMatrixf)>(name,v);
            if(model) return call<decltype(&glLightModelfv)>(name,U(0),v);
            return call<decltype(&glLightfv)>(name,U(0),U(1),v);
        }
        if(n=="glPixelStorei") {
            if (U(0)!=GL_PACK_ALIGNMENT && U(0)!=GL_UNPACK_ALIGNMENT) return false;
            if(!call<decltype(&glPixelStorei)>(name,U(0),I(1))) return false;
            if(U(0)==GL_UNPACK_ALIGNMENT && (I(1)==1 || I(1)==2 || I(1)==4 || I(1)==8)) unpack=I(1);
            return true;
        }
        if(n=="glCompressedTexImage2D" || n=="glTexImage2D") {
            size_t bytes=0;
            const bool compressed=n=="glCompressedTexImage2D";
            if(I(3)<0 || I(4)<0) return false;
            if(compressed) {
                if(I(6)<0) return false;
                bytes=size_t(I(6));
            }
            Address src=P(7);
            if(!compressed) {
                if(!read(g,g.stack_pointer(),&src,sizeof(src))) return false;
                if(src) {
                    size_t pixel=0;
                    if(U(7)==GL_UNSIGNED_BYTE) {
                        switch(U(6)) {
                            case GL_ALPHA: case GL_LUMINANCE: pixel=1; break;
                            case GL_LUMINANCE_ALPHA: pixel=2; break;
                            case GL_RGB: pixel=3; break;
                            case GL_RGBA: pixel=4; break;
                            default: return false;
                        }
                    } else if(U(7)==GL_UNSIGNED_SHORT_5_6_5 || U(7)==GL_UNSIGNED_SHORT_4_4_4_4 ||
                              U(7)==GL_UNSIGNED_SHORT_5_5_5_1) pixel=2;
                    else return false;
                    const size_t row=size_t(I(3))*pixel;
                    const size_t aligned=(row+unpack-1)&~(unpack-1);
                    if(aligned>limit) return false;
                    if(I(4)) {
                        if(aligned && size_t(I(4)-1)>(limit-row)/aligned) return false;
                        bytes=aligned*size_t(I(4)-1)+row;
                    }
                }
            }
            if(bytes>limit || (compressed && bytes && !src)) return false;
            std::vector<unsigned char> pixels(bytes);
            if(!read(g,src,pixels.data(),bytes)) return false;
            // Core desktop OpenGL does not accept the Android ETC1
            // OES format enum. Decode the exact source pixels, like Light,
            // rather than dropping texture uploads or recoloring the image.
            if (compressed && ctx.DesktopCompatibility() && U(2)==0x8d64) {
                std::vector<unsigned char> rgba;
                if (!DecodeEtc1Rgba(pixels.data(),pixels.size(),I(3),I(4),rgba)) return false;
                const bool change=unpack!=1;
                if (change && !call<decltype(&glPixelStorei)>("glPixelStorei",GL_UNPACK_ALIGNMENT,1))
                    return false;
                const bool uploaded=call<decltype(&glTexImage2D)>(
                    "glTexImage2D",U(0),I(1),GL_RGBA,I(3),I(4),I(5),GL_RGBA,GL_UNSIGNED_BYTE,rgba.data());
                const bool restored=!change || call<decltype(&glPixelStorei)>(
                    "glPixelStorei",GL_UNPACK_ALIGNMENT,static_cast<GLint>(unpack));
                return uploaded && restored;
            }
            if(compressed) return call<decltype(&glCompressedTexImage2D)>(name,U(0),I(1),U(2),
               I(3),I(4),I(5),I(6),src ? pixels.data() : nullptr);
            return call<decltype(&glTexImage2D)>(name,U(0),I(1),I(2),I(3),I(4),I(5),U(6),U(7),
               src ? pixels.data() : nullptr);
        }
#undef U
#undef I
#undef B
#undef F
#undef P
        return false;
    }
};
GuestGles1::GuestGles1(Gles1Context& c, std::uint64_t s) : impl_(new Impl(c,s)) {}
GuestGles1::~GuestGles1() {
    const auto remove=impl_->framebuffer_proc<void(*)(GLsizei,const GLuint*)>("glDeleteFramebuffers");
    if (remove) for (const auto& id:impl_->framebuffers) remove(1,&id.second);
}
bool GuestGles1::Initialize(GuestMachine& g) {
    if(!impl_->str) return true;
    if(!impl_->strings.empty() || impl_->str>UINT64_MAX-stringSpace) return false;
    auto fn=impl_->proc<decltype(&glGetString)>("glGetString");
    if(!fn) return false;
    std::vector<uint8_t> data;
    std::map<GLenum, Address> built;
    for(auto name : {GL_VENDOR,GL_RENDERER,GL_VERSION,GL_EXTENSIONS}) {
        const auto* s=fn(name);
        if(!s) return false;
        // The Android guest gets its GLES contract, not the desktop
        // driver's feature level. Advertise no unmapped extensions.
        if (name==GL_VERSION && impl_->ctx.DesktopCompatibility())
            s=reinterpret_cast<const GLubyte*>("OpenGL ES-CM 1.1 Swordfare");
        const auto len=name==GL_EXTENSIONS ? 0 : std::strlen(reinterpret_cast<const char*>(s));
        if(len>=stringSpace-data.size()) return false;
        built.emplace(name,impl_->str+data.size());
        data.insert(data.end(),s,s+len);
        data.push_back(0);
    }
    if(!g.map_region(impl_->str,stringSpace,{true,false,false},data.data(),data.size())) return false;
    impl_->strings=std::move(built);
    return true;
}
bool GuestGles1::Dispatch(const std::string& name, GuestMachine& g) { return impl_->dispatch(name,g); }
const std::vector<std::string>& GuestGles1::Entrypoints() {
    static const auto entries=[] {
        std::vector<std::string> out(std::begin(core),std::end(core));
        out.emplace_back("glClientActiveTexture");
        out.emplace_back("glReadPixels");
        for (const auto* name:{"glGenFramebuffers","glBindFramebuffer","glFramebufferTexture2D",
                              "glCheckFramebufferStatus","glDeleteFramebuffers"}) {
            out.emplace_back(name);out.emplace_back(std::string(name)+"OES");
        }
        std::sort(out.begin(),out.end());
        out.erase(std::unique(out.begin(),out.end()),out.end());
        return out;
    }();
    return entries;
}
bool GuestGles1::Available(const std::string& name) const {
    if (!Supports(name)) return false;
    for (const auto* fn:{"glGenFramebuffers","glBindFramebuffer","glFramebufferTexture2D",
                         "glCheckFramebufferStatus","glDeleteFramebuffers"}) {
        if (name==fn || name==std::string(fn)+"OES")
            return impl_->framebuffer_proc<void(*)()>(fn)!=nullptr;
    }
    if (name=="glClearDepthf" && impl_->ctx.DesktopCompatibility())
        return impl_->ctx.GetProcAddress("glClearDepth")!=nullptr;
    return impl_->ctx.GetProcAddress(name.c_str())!=nullptr;
}
bool GuestGles1::Supports(const std::string& name) {
    const auto& entries=Entrypoints();
    return std::binary_search(entries.begin(),entries.end(),name);
}
}
