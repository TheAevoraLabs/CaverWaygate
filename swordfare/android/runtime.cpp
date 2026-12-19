#include "runtime.h"
#include "device_profile.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <cerrno>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winternl.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#include <limits>
#include <iterator>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>

namespace swordfare::android {
namespace {
constexpr Word kHandleBase = 0x7ff100000000ull;
constexpr std::size_t kAssetLimit = 64 * 1024 * 1024;
constexpr std::size_t kStringLimit = 1024 * 1024;
enum class Kind { Class, Object, String, ByteArray, Asset, Manager };
#ifdef _WIN32
struct AssetFile {
    HANDLE value=INVALID_HANDLE_VALUE;
    AssetFile()=default;
    ~AssetFile(){ if(valid()) ::CloseHandle(value); }
    AssetFile(const AssetFile&)=delete;
    AssetFile& operator=(const AssetFile&)=delete;
    bool valid() const { return value!=INVALID_HANDLE_VALUE; }
    void reset(HANDLE h){ if(valid()) ::CloseHandle(value); value=h; }
    HANDLE release(){ return std::exchange(value,INVALID_HANDLE_VALUE); }
    std::ptrdiff_t read_at(void* out,std::size_t count,std::size_t offset) const {
        LARGE_INTEGER pos{};
        pos.QuadPart=static_cast<LONGLONG>(offset);
        DWORD read=0;
        if (!::SetFilePointerEx(value,pos,nullptr,FILE_BEGIN) ||
            !::ReadFile(value,out,static_cast<DWORD>(count),&read,nullptr)) return -1;
        return read;
    }
};
#else
struct AssetFile {
    int value=-1;
    AssetFile()=default;
    ~AssetFile(){ if(valid()) ::close(value); }
    AssetFile(const AssetFile&)=delete;
    AssetFile& operator=(const AssetFile&)=delete;
    bool valid() const { return value>=0; }
    void reset(int fd){ if(valid()) ::close(value); value=fd; }
    int release(){ return std::exchange(value,-1); }
    std::ptrdiff_t read_at(void* out,std::size_t count,std::size_t offset) const {
        std::ptrdiff_t n;
        do { n=::pread(value,out,count,static_cast<off_t>(offset)); } while(n<0 && errno==EINTR);
        return n;
    }
};
#endif
struct Object {
    Kind kind;
    Word id = 0, class_id = 0;
    std::string text;
    std::vector<std::uint8_t> data;
    std::size_t pos = 0;
    Word guest_buffer = 0;
    AssetFile asset_contents;
    std::size_t asset_size=0;
};
struct MethodEntry {
    Word klass;
    std::string name, descriptor;
    bool is_static;
    Runtime::Method callback;
};
constexpr Word negative(int value) {
    return static_cast<Word>(static_cast<std::int64_t>(value));
}
std::int32_t int32(Word value) { return static_cast<std::int32_t>(value); }

std::optional<std::pair<std::vector<char>,char>> signature(const std::string& d) {
    if(d.size()<3 || d.front()!='(') return {};
    std::size_t i=1;
    auto one=[&](bool allow_void)->char {
        if(i>=d.size()) return 0;
        bool array=false;
        while(i<d.size() && d[i]=='[') {array=true; ++i;}
        if(i>=d.size()) return 0;
        char c=d[i++];
        if(c=='L') {
            auto semicolon=d.find(';',i);
            if(semicolon==std::string::npos || semicolon==i) return 0;
            i=semicolon+1;
        } else if(std::string_view("ZBCSIJFD").find(c)==std::string_view::npos &&
                  !(allow_void && !array && c=='V')) return 0;
        return array?'L':c;
    };
    std::vector<char> args;
    while(i<d.size() && d[i]!=')') {
        char c=one(false);
        if(!c || args.size()>=32) return {};
        args.push_back(c);
    }
    if(i>=d.size()) return {};
    ++i; char result=one(true);
    if(!result || i!=d.size()) return {};
    return std::pair{std::move(args),result};
}
#ifdef _WIN32
bool regular_disk_object(HANDLE handle,bool directory) {
    FILE_ATTRIBUTE_TAG_INFO info{};
    return ::GetFileType(handle)==FILE_TYPE_DISK &&
        ::GetFileInformationByHandleEx(handle,FileAttributeTagInfo,&info,sizeof info) &&
        !(info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
        bool(info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY)==directory;
}

bool matches_opened_root(HANDLE handle, const std::filesystem::path& expected) {
    constexpr DWORD flags=FILE_NAME_NORMALIZED|VOLUME_NAME_DOS;
    const DWORD length=::GetFinalPathNameByHandleW(handle,nullptr,0,flags);
    if (!length || length>32768) return false;
    std::wstring actual(length,L'\0');
    const DWORD copied=::GetFinalPathNameByHandleW(handle,actual.data(),length,flags);
    if (!copied || copied>=length) return false;
    actual.resize(copied);
    if (actual.rfind(LR"(\\?\UNC\)",0)==0) actual=LR"(\\)"+actual.substr(8);
    else if (actual.rfind(LR"(\\?\)",0)==0) actual.erase(0,4);
    auto path=expected.native();
    if (path.rfind(LR"(\\?\UNC\)",0)==0) path=LR"(\\)"+path.substr(8);
    else if (path.rfind(LR"(\\?\)",0)==0) path.erase(0,4);
    return ::CompareStringOrdinal(actual.c_str(),-1,path.c_str(),-1,TRUE)==CSTR_EQUAL;
}
#endif

struct AssetRoot {
    std::filesystem::path path;
    AssetFile directory;
    explicit AssetRoot(const std::filesystem::path& dir) {
        if(dir.empty()) return;
        std::error_code ec;
        const auto absolute=std::filesystem::absolute(dir,ec).lexically_normal();
        if(ec || absolute==absolute.root_path()) return;
        path=std::filesystem::canonical(absolute,ec);
        if(ec || path!=absolute) {path.clear();return;}
#ifdef _WIN32
        directory.reset(::CreateFileW(path.c_str(),FILE_TRAVERSE|FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if (directory.valid() && (!regular_disk_object(directory.value,true) ||
                                  !matches_opened_root(directory.value,path)))
            directory.reset(INVALID_HANDLE_VALUE);
#else
        directory.reset(::open(path.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW));
#endif
    }
};

enum class AssetRead { Missing, Invalid, Found };
AssetRead find_asset(const AssetRoot& root,const std::filesystem::path& rel,
                     AssetFile& inode,std::size_t& size) {
    if(!root.directory.valid())return AssetRead::Missing;
    AssetFile current;
#ifdef _WIN32
    // Resolve one component at a time through the held directory, never
    // reopen a checked object by pathname. Refuse junctions and symlinks.
    static const auto nt=reinterpret_cast<decltype(&::NtCreateFile)>(
        ::GetProcAddress(::GetModuleHandleW(L"ntdll.dll"),"NtCreateFile"));
    if (!nt) return AssetRead::Invalid;
    HANDLE parent=root.directory.value;
    for(auto i=rel.begin();i!=rel.end();++i) {
        const bool last=std::next(i)==rel.end();
        auto name=i->native();
        if(name.empty() || name.size()>255 || name==L"." || name==L".." ||
            name.find_first_of(LR"(<>:"/\|?*)")!=name.npos ||
            name.find(L'\0')!=name.npos ||
            name.back()==L'.' || name.back()==L' ') return AssetRead::Invalid;
        const auto length=static_cast<USHORT>(name.size()*sizeof(wchar_t));
        UNICODE_STRING object_name{length,length,name.data()};
        OBJECT_ATTRIBUTES attrs{};
        InitializeObjectAttributes(&attrs,&object_name,OBJ_CASE_INSENSITIVE,parent,nullptr);
        IO_STATUS_BLOCK io{};
        HANDLE handle=nullptr;
        const ACCESS_MASK access=FILE_READ_ATTRIBUTES|SYNCHRONIZE|(last?FILE_READ_DATA:FILE_TRAVERSE);
        const auto status=nt(&handle,access,&attrs,&io,nullptr,FILE_ATTRIBUTE_NORMAL,
            FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,FILE_OPEN,
            FILE_SYNCHRONOUS_IO_NONALERT|FILE_OPEN_REPARSE_POINT|
                (last?FILE_NON_DIRECTORY_FILE:FILE_DIRECTORY_FILE),nullptr,0);
        if (status<0) {
            const auto code=static_cast<std::uint32_t>(status);
            return code==0xc0000034u || code==0xc000003au ? AssetRead::Missing : AssetRead::Invalid;
        }
        current.reset(handle);
        if (!regular_disk_object(handle,!last)) return AssetRead::Invalid;
        parent=handle;
    }
    LARGE_INTEGER length{};
    if (!current.valid() || !::GetFileSizeEx(current.value,&length) ||
        length.QuadPart<0 || static_cast<std::uint64_t>(length.QuadPart)>kAssetLimit)
        return AssetRead::Invalid;
    inode.reset(current.release());
    size=static_cast<std::size_t>(length.QuadPart);
#else
    // The root FD is already pinned. Start there, holding owned descriptors only
    // for nested components, and validate the final inode before any content I/O.
    int parent=root.directory.value;
    for(auto i=rel.begin();i!=rel.end();++i) {
        const bool last=std::next(i)==rel.end();
        const int flags=O_PATH|O_NOFOLLOW|O_CLOEXEC|(last?0:O_DIRECTORY);
        const int fd=::openat(parent,i->c_str(),flags);
        if(fd<0)return errno==ENOENT?AssetRead::Missing:AssetRead::Invalid;
        current.reset(fd);
        parent=fd;
    }
    struct stat st{};
    if(::fstat(current.value,&st)<0 || !S_ISREG(st.st_mode) || st.st_size<0 ||
       static_cast<std::uintmax_t>(st.st_size)>kAssetLimit)return AssetRead::Invalid;
    // Match eager-open permissions even for a metadata-only caller.
    const auto pinned="/proc/self/fd/"+std::to_string(current.value);
    const int fd=::open(pinned.c_str(),O_RDONLY|O_CLOEXEC);
    if(fd<0)return AssetRead::Invalid;
    inode.reset(fd);
    size=static_cast<std::size_t>(st.st_size);
#endif
    return AssetRead::Found;
}
} // namespace

struct Runtime::State {
    GuestMemory memory; Layout layout;
    AssetRoot asset_root, global_assets, selected_mod_assets;
    std::vector<std::unique_ptr<AssetRoot>> instance_assets;
    bool resource_directory;
    std::size_t used=0, overlay_hits=0;
    AssetIoStats io;
    Word id=kHandleBase;
    std::map<Word,std::shared_ptr<Object>> handles;
    std::map<std::string,Word> classes;
    std::map<Word,MethodEntry> methods;
    struct Field { Word klass; std::string name, descriptor, text; int integer=0; bool null_object=false; };
    std::map<Word,Field> fields;
    std::map<Word,std::pair<Word,bool>> pins;
    Word manager=0;
    bool device_profile_registered=false;
    std::function<std::optional<int>(const std::filesystem::path&)> open_asset_fd;
    std::string error;

    State(GuestMemory m,Layout l,const std::filesystem::path& dir,const AssetOverlays& overlays,bool direct_resources)
        :memory(std::move(m)),layout(l),asset_root(dir),
         global_assets(overlays.global_root), selected_mod_assets(overlays.selected_mod_root), resource_directory(direct_resources) {
        if(!memory.read || !memory.write || !layout.env || !layout.vm ||
           !layout.heap || layout.heap_size>std::numeric_limits<Word>::max()-layout.heap)
            throw std::invalid_argument("invalid Android guest layout");
        if((!overlays.global_root.empty() && !global_assets.directory.valid()) ||
           (!overlays.selected_mod_root.empty() && !selected_mod_assets.directory.valid()))
            throw std::invalid_argument("invalid Android asset overlay root");
        if (overlays.instance_roots.size() > AssetOverlays::max_instance_roots)
            throw std::invalid_argument("too many instance asset roots");
        for (const auto& path : overlays.instance_roots) {
            auto root=std::make_unique<AssetRoot>(path);
            if (!root->directory.valid()) throw std::invalid_argument("invalid instance asset root");
            instance_assets.push_back(std::move(root));
        }
        manager=make(Kind::Manager);
    }
    Word callback_string=0,callback_scratch=0;
    Result fail(std::string text){error=std::move(text);return {};}
    Word ref(const std::shared_ptr<Object>& p) {
        if(!p || handles.size()>=65536 || id==std::numeric_limits<Word>::max()) return 0;
        const Word out=++id; handles.emplace(out,p); return out;
    }
    Word make(Kind k,Word class_id=0) {
        auto p=std::make_shared<Object>(); p->kind=k;p->class_id=class_id;
        Word out=ref(p); p->id=out; return out;
    }
    std::shared_ptr<Object> lookup(Word number) const {
        auto it=handles.find(number);return it==handles.end()?nullptr:it->second;
    }
    std::shared_ptr<Object> lookup(Word number,Kind kind) const {
        auto p=lookup(number);return p && p->kind==kind?p:nullptr;
    }
    std::optional<std::string> read_string(Word ptr,std::size_t limit=4096) {
        if(!ptr || ptr>std::numeric_limits<Word>::max()-limit) return {};
        std::string value;
        for(std::size_t i=0;i<limit;++i) {
            char c;
            if(!memory.read(ptr+i,&c,1)) return {};
            if(!c) return value;
            value.push_back(c);
        }
        return {};
    }
    bool get(Word ptr,Word& out) {
        if(!ptr || ptr>std::numeric_limits<Word>::max()-8) return false;
        std::array<unsigned char,8> b{};
        if(!memory.read(ptr,b.data(),b.size())) return false;
        out=0;for(unsigned i=0;i<8;++i) out|=Word(b[i])<<(8*i);
        return true;
    }
    bool put(Word ptr,Word value) {
        if(!ptr || ptr>std::numeric_limits<Word>::max()-8) return false;
        std::array<unsigned char,8> b{};
        for(unsigned i=0;i<8;++i) b[i]=static_cast<unsigned char>(value>>(8*i));
        return memory.write(ptr,b.data(),b.size());
    }
    bool bytes_out(Word ptr,const void* b,std::size_t n) {
        return !n || (ptr && ptr<=std::numeric_limits<Word>::max()-n && memory.write(ptr,b,n));
    }
    Word alloc(std::size_t n) {
        if(n==0)n=1;
        const std::size_t pad=(8-((layout.heap+used)&7))&7;
        if(pad>layout.heap_size-used || n>layout.heap_size-used-pad) return 0;
        Word out=layout.heap+used+pad;used+=pad+n;return out;
    }
    Result call(unsigned index,unsigned base,const Arguments& a,bool is_static) {
        auto m=methods.find(a[2]);
        if(m==methods.end() || m->second.is_static!=is_static) return fail("unregistered JNI method");
        auto receiver=lookup(a[1],is_static?Kind::Class:Kind::Object);
        if(!receiver || (is_static?receiver->id:receiver->class_id)!=m->second.klass)
            return fail("wrong JNI receiver");
        constexpr std::string_view returns="LZBCSIJFDV";
        const unsigned ord=(index-base)/3, form=(index-base)%3;
        const auto sig=signature(m->second.descriptor);
        if(!sig || ord>=returns.size() || sig->second!=returns[ord] || sig->second=='F' || sig->second=='D')
            return fail("JNI call return/slot mismatch or unsupported FP return");
        std::vector<Word> args;
        Word stack=0,gr=0,vr=0,offsets=0;
        std::int64_t go=0,vo=0;
        if(form==1 && !sig->first.empty()) {
            if(a[3]>std::numeric_limits<Word>::max()-32 || !get(a[3],stack) ||
               !get(a[3]+8,gr) || !get(a[3]+16,vr) || !get(a[3]+24,offsets))
                return fail("invalid AArch64 va_list");
            go=int32(offsets);vo=int32(offsets>>32);
            if(go < -64 || go > 0 || go%8 || vo < -128 || vo > 0 || vo%16)
                return fail("invalid AArch64 va_list offsets");
        }
        for(std::size_t i=0;i<sig->first.size();++i) {
            const char t=sig->first[i];const bool fp=t=='F'||t=='D';
            Word val=0;
            if(form==0) {
                if(fp || i+3>=a.size()) return fail("direct JNI FP or stack arguments unsupported");
                val=a[i+3];
            } else if(form==2) {
                if(a[3]>std::numeric_limits<Word>::max()-i*8 || !get(a[3]+i*8,val))
                    return fail("invalid JNI jvalue argument");
                if(t=='F')val&=0xffffffffu;
            } else {
                auto& off=fp?vo:go;
                const Word top=fp?vr:gr;
                Word ptr=0;
                if(off<0) {
                    if(top<static_cast<Word>(-off)) return fail("invalid va_list register area");
                    ptr=top-static_cast<Word>(-off);off+=fp?16:8;
                } else {
                    if(!stack || stack>std::numeric_limits<Word>::max()-8) return fail("invalid va_list stack");
                    ptr=stack;stack+=8;
                }
                if(!get(ptr,val)) return fail("invalid va_list argument");
                if(t=='F') {
                    double d;float f;std::uint32_t bits;
                    std::memcpy(&d,&val,8);f=static_cast<float>(d);std::memcpy(&bits,&f,4);val=bits;
                }
            }
            if(t=='L' && val && !lookup(val)) return fail("invalid JNI object argument");
            args.push_back(val);
        }
        try {
            auto result=m->second.callback(a[1],args);
            if(!result) return fail("host JNI callback reported failure");
            if(sig->second=='L' && *result && !lookup(*result))return fail("invalid returned JNI reference");
            return result;
        } catch(const std::exception&) {return fail("host JNI callback threw");}
    }
};

Runtime::Runtime(GuestMemory g,Layout l,std::filesystem::path root,AssetOverlays overlays, bool direct_resources)
    :state_(std::make_unique<State>(std::move(g),l,root,overlays,direct_resources)) {}
Runtime::~Runtime()=default;
const std::string& Runtime::diagnostic() const{return state_->error;}
Word Runtime::asset_manager() const{return state_->manager;}
AssetIoStats Runtime::asset_io_stats() const {return state_->io;}
std::size_t Runtime::asset_overlay_hits() const{return state_->overlay_hits;}
void Runtime::set_asset_fd_opener(std::function<std::optional<int>(const std::filesystem::path&)> opener) {
    state_->open_asset_fd=std::move(opener);
}
Word Runtime::register_class(std::string name){
    auto& s=*state_;auto old=s.classes.find(name);
    if(old!=s.classes.end()) return old->second;
    if(name.empty()) return 0;
    Word ref=s.make(Kind::Class);
    if(ref){s.lookup(ref)->text=name;s.classes.emplace(std::move(name),ref);}
    return ref;
}
Word Runtime::register_object(Word class_handle){
    auto& s=*state_;auto c=s.lookup(class_handle,Kind::Class);
    return c?s.make(Kind::Object,c->id):0;
}
Word Runtime::make_string(std::string text){
    auto& s=*state_;if(text.size()>kStringLimit || text.find('\0')!=std::string::npos)return 0;
    Word c=register_class("java/lang/String");if(!c)return 0;
    Word ref=s.make(Kind::String,c);if(ref)s.lookup(ref)->text=std::move(text);return ref;
}
Word Runtime::begin_text_callback(std::string text,Word scratch,std::size_t capacity) {
    auto& s=*state_;
    if (s.callback_string || !scratch || text.size()>=capacity ||
        !s.bytes_out(scratch,text.c_str(),text.size()+1)) return 0;
    const Word r=make_string(std::move(text));
    if (r) { s.callback_string=r;s.callback_scratch=scratch; }
    return r;
}
void Runtime::end_text_callback(Word handle) {
    auto& s=*state_;
    if (!handle || handle!=s.callback_string) return;
    s.handles.erase(handle);
    s.callback_string=s.callback_scratch=0;
}
std::optional<std::string> Runtime::string_value(Word ref) const {
    auto o=state_->lookup(ref,Kind::String);if(!o)return {};
    return o->text;
}
bool Runtime::register_device_profile() {
    auto& s=*state_;
    if (s.device_profile_registered) return true;
    const auto build=register_class("android/os/Build");
    const auto version=register_class("android/os/Build$VERSION");
    if (!build || !version) return false;
    auto string_field=[&](Word klass,const char* name,std::string_view value) {
        s.fields.emplace(++s.id,State::Field{klass,name,"Ljava/lang/String;",std::string(value),0});
    };
    string_field(build,"MODEL",device::model);
    string_field(build,"BRAND",device::brand);
    string_field(build,"MANUFACTURER",device::brand);
    string_field(build,"DEVICE",device::device);
    string_field(build,"PRODUCT",device::device);
    string_field(build,"HARDWARE",device::device);
    string_field(build,"CPU_ABI",device::abi);
    string_field(version,"RELEASE",device::release);
    string_field(version,"CODENAME","REL");
    s.fields.emplace(++s.id,State::Field{version,"SDK_INT","I",{},device::sdk});
    s.device_profile_registered=true;
    return true;
}
bool Runtime::register_null_static_object(Word klass,std::string name,std::string descriptor) {
    auto& s=*state_; const auto cls=s.lookup(klass,Kind::Class);
    if (!cls || name.empty() || descriptor.size()<3 || descriptor.front()!='L' ||
        descriptor.back()!=';' || s.fields.size()>=65536) return false;
    for (const auto& [id,field]:s.fields)
        if (field.klass==cls->id && field.name==name && field.descriptor==descriptor) return false;
    s.fields.emplace(++s.id,State::Field{cls->id,std::move(name),std::move(descriptor),{},0,true});
    return true;
}
bool Runtime::register_method(Word klass,std::string name,std::string d,bool is_static,Method callback){
    auto& s=*state_;auto c=s.lookup(klass,Kind::Class);
    if(!c || name.empty() || !signature(d) || !callback || s.methods.size()>=65536)return false;
    for(const auto& pair:s.methods){
        const auto& m=pair.second;
        if(m.klass==c->id && m.name==name && m.descriptor==d && m.is_static==is_static)return false;
    }
    s.methods.emplace(++s.id,MethodEntry{c->id,std::move(name),std::move(d),is_static,std::move(callback)});
    return true;
}

Result Runtime::vm(unsigned index,const Arguments& a){
    auto& s=*state_;s.error.clear();
    if(a[0]!=s.layout.vm)return s.fail("wrong JavaVM pointer");
    if(index==6) {
        if(a[2]!=0x00010002 && a[2]!=0x00010004 && a[2]!=0x00010006)
            return negative(-3);
        return s.put(a[1],s.layout.env)?Result{0}:s.fail("cannot write GetEnv output");
    }
    return s.fail("unsupported JavaVM slot "+std::to_string(index));
}

Result Runtime::jni(unsigned index,const Arguments& a){
    auto& s=*state_;s.error.clear();
    if(a[0]!=s.layout.env)return s.fail("wrong JNIEnv pointer");
    if(index>=34 && index<=63)return s.call(index,34,a,false);
    if(index>=114 && index<=143)return s.call(index,114,a,true);
    switch(index) {
    case 4:return 0x00010006;
    case 6:{
        auto name=s.read_string(a[1]);
        if(!name)return s.fail("bad FindClass string");
        auto c=s.classes.find(*name);
        if(c==s.classes.end())return s.fail("unregistered JNI class: "+*name);
        return s.ref(s.lookup(c->second));
    }
    case 21: case 25:{
        if(!a[1])return 0;
        auto o=s.lookup(a[1]);
        if (o && o->id==s.callback_string) return s.fail("cannot retain callback-local text");
        return o?Result{s.ref(o)}:s.fail("invalid JNI reference");
    }
    case 22: case 23:{
        if(!a[1] || a[1]==s.manager)return 0;
        auto o=s.lookup(a[1]);
        if(!o)return s.fail("invalid JNI reference");
        // Class definitions retain their canonical entry; aliases are removable.
        if(o->kind!=Kind::Class || o->id!=a[1])s.handles.erase(a[1]);
        return 0;
    }
    case 24:{
        auto l=s.lookup(a[1]),r=s.lookup(a[2]);
        if((a[1]&&!l)||(a[2]&&!r))return s.fail("invalid IsSameObject reference");
        return l==r?1:0;
    }
    case 31:{
        auto p=s.lookup(a[1]);if(!p || !p->class_id)return s.fail("object has no registered class");
        return s.ref(s.lookup(p->class_id,Kind::Class));
    }
    case 33:case 113:{
        auto c=s.lookup(a[1],Kind::Class);
        auto name=s.read_string(a[2]),d=s.read_string(a[3]);
        if(!c || !name || !d)return s.fail("invalid method lookup");
        for(const auto& pair:s.methods){
            const auto& m=pair.second;
            if(m.klass==c->id && m.name==*name && m.descriptor==*d && m.is_static==(index==113))return pair.first;
        }
        return s.fail("host JNI method not registered: "+*name+" "+*d);
    }
    case 144:{
        const auto cls=s.lookup(a[1],Kind::Class);
        const auto name=s.read_string(a[2],256),desc=s.read_string(a[3],256);
        if (!cls || !name || !desc) return s.fail("invalid static field lookup");
        for (const auto& entry:s.fields)
            if (entry.second.klass==cls->id && entry.second.name==*name &&
                entry.second.descriptor==*desc) return entry.first;
        return s.fail("host JNI static field not registered: "+*name+" "+*desc);
    }
    case 145:case 150:{
        const auto cls=s.lookup(a[1],Kind::Class);
        const auto it=s.fields.find(a[2]);
        const bool object=index==145;
        if (!cls || it==s.fields.end() || cls->id!=it->second.klass)
            return s.fail("invalid static field access");
        const auto& field=it->second;
        if (object && field.null_object) return 0;
        if (field.descriptor!=(object?"Ljava/lang/String;":"I"))
            return s.fail("invalid static field accessor type");
        if (!object) return static_cast<Word>(field.integer);
        const auto value=make_string(it->second.text);
        return value ? Result{value} : s.fail("JNI string limit");
    }
    case 167:{
        auto str=s.read_string(a[1],kStringLimit);
        if(!str)return s.fail("invalid NewStringUTF address or length");
        auto ref=make_string(std::move(*str));
        return ref?Result{ref}:s.fail("JNI string limit");
    }
    case 168:case 169:{
        auto p=s.lookup(a[1],Kind::String);if(!p)return s.fail("invalid JNI string");
        if(index==168)return p->text.size();
        if (p->id==s.callback_string) {
            const std::uint8_t yes=1;
            if (a[2] && !s.bytes_out(a[2],&yes,1)) return s.fail("cannot pin callback text");
            return s.callback_scratch;
        }
        Word dest=s.alloc(p->text.size()+1);const std::uint8_t yes=1;
        if(!dest || !s.bytes_out(dest,p->text.c_str(),p->text.size()+1) ||
           (a[2] && !s.bytes_out(a[2],&yes,1)))return s.fail("cannot copy JNI string");
        s.pins.emplace(dest,std::pair{p->id,false});return dest;
    }
    case 170:{
        auto p=s.lookup(a[1],Kind::String);
        if (p && p->id==s.callback_string && a[2]==s.callback_scratch) return 0;
        auto it=s.pins.find(a[2]);
        if(!p || it==s.pins.end() || it->second!=std::pair{p->id,false})return s.fail("invalid JNI string release");
        s.pins.erase(it);return 0;
    }
    case 171:{
        auto p=s.lookup(a[1],Kind::ByteArray);return p?Result{p->data.size()}:s.fail("invalid JNI byte array");
    }
    case 176:{
        if(int32(a[1])<0 || a[1]>kAssetLimit)return s.fail("invalid JNI byte array length");
        Word id=s.make(Kind::ByteArray);if(!id)return s.fail("JNI object limit");
        s.lookup(id)->data.resize(static_cast<std::size_t>(a[1]));return id;
    }
    case 200:case 208:{
        auto p=s.lookup(a[1],Kind::ByteArray);
        if(!p || a[2]>p->data.size() || a[3]>p->data.size()-a[2])return s.fail("JNI byte array region out of bounds");
        if(!a[3])return 0;
        auto* ptr=p->data.data()+a[2];
        const bool ok=index==200?s.bytes_out(a[4],ptr,a[3]):
            (a[4] && a[4]<=std::numeric_limits<Word>::max()-a[3] && s.memory.read(a[4],ptr,a[3]));
        return ok?Result{0}:s.fail("invalid JNI byte region address");
    }
    case 17:case 228:return 0; // Unsupported JNI calls terminate at the bridge; there is no pending Java exception.
    case 219:return s.layout.vm && s.put(a[1],s.layout.vm)?Result{0}:s.fail("invalid GetJavaVM output");
    default:return s.fail("unsupported JNI slot "+std::to_string(index));
    }
}

Result Runtime::asset(std::string_view name,const Arguments& a){
    auto& s=*state_;s.error.clear();
    if(name=="AAssetManager_fromJava"){
        if(a[0]!=s.layout.env || !s.lookup(a[1],Kind::Manager))return s.fail("invalid AssetManager Java reference");
        return s.manager;
    }
    if(name=="AAssetManager_open") {
        if(!s.lookup(a[0],Kind::Manager) || a[2]>3)return s.fail("invalid AssetManager open arguments");
        auto n=s.read_string(a[1]);if(!n)return s.fail("invalid guest asset path");
        std::filesystem::path rel(*n);
        if(rel.empty()||rel.is_absolute()||n->find('\\')!=std::string::npos)return Word{0};
        for(const auto& part:rel)if(part.empty() || part==".." || part==".")return Word{0};
        const bool overlay_eligible=*rel.begin()=="resources" && std::next(rel.begin())!=rel.end();
        std::array<const AssetRoot*,AssetOverlays::max_instance_roots+3> candidates{};
        std::size_t count=0;
        if (overlay_eligible) {
            candidates[count++]=&s.global_assets;
            candidates[count++]=&s.selected_mod_assets;
            for (const auto& root:s.instance_assets) candidates[count++]=root.get();
        }
        candidates[count++]=&s.asset_root;
        for (std::size_t i=0;i<count;++i) {
            const auto* root=candidates[i];
            AssetFile file;
            std::size_t size=0;
            std::filesystem::path physical = rel;
            if (s.resource_directory && root == &s.asset_root) {
                if (!overlay_eligible) continue;
                physical.clear();
                for (auto i=std::next(rel.begin()); i!=rel.end(); ++i) physical /= *i;
            }
            const auto status=find_asset(*root,physical,file,size);
            if(status==AssetRead::Missing)continue;
            if(status==AssetRead::Invalid)return Word{0};
            Word ref=s.make(Kind::Asset);if(!ref)return s.fail("asset handle limit");
            auto object=s.lookup(ref);
            object->asset_contents.reset(file.release());object->asset_size=size;
            object->text=(root->path/physical).string();
            ++s.io.opens;
            if (root!=&s.asset_root) ++s.overlay_hits;
            return ref;
        }
        return Word{0};
    }
    auto p=s.lookup(a[0],Kind::Asset);
    if(!p)return s.fail("invalid asset handle");
    if(name=="AAsset_close"){s.handles.erase(a[0]);return 0;}
    if(name=="AAsset_openFileDescriptor" || name=="AAsset_openFileDescriptor64"){
        if(!s.open_asset_fd)return s.fail("asset descriptor provider not configured");
        if(!s.put(a[1],0) || !s.put(a[2],p->asset_size))return s.fail("bad asset descriptor outputs");
        auto fd=s.open_asset_fd(p->text);
        if(!fd || *fd<0)return negative(-1);
        return static_cast<Word>(*fd);
    }
    if(name=="AAsset_getLength"||name=="AAsset_getLength64")return p->asset_size;
    if(name=="AAsset_getRemainingLength"||name=="AAsset_getRemainingLength64")return p->asset_size-p->pos;
    auto load=[&](std::uint8_t* dst,std::size_t count,std::size_t offset) {
        std::size_t done=0;
        while(done<count) {
            const auto n=p->asset_contents.read_at(dst+done,count-done,offset+done);
            if(n<=0)return false;
            done+=static_cast<std::size_t>(n);
            s.io.bytes_read+=static_cast<std::uint64_t>(n);
        }
        return true;
    };
    if(name=="AAsset_getBuffer"){
        if(!p->guest_buffer){
            // Materialize only on this explicit API; don't advance the cursor.
            std::vector<std::uint8_t> bytes(p->asset_size);
            if(!load(bytes.data(),bytes.size(),0))return s.fail("cannot read asset buffer");
            Word out=s.alloc(p->asset_size ? p->asset_size : 1);
            if(!out || !s.bytes_out(out,bytes.data(),bytes.size()))return s.fail("cannot map asset buffer");
            p->guest_buffer=out;
            ++s.io.materializations;
        }
        return p->guest_buffer;
    }
    if(name=="AAsset_read"){
        const std::size_t n=std::min<std::size_t>(a[2],p->asset_size-p->pos);
        if(!n)return 0;
        std::vector<std::uint8_t> bytes(n);
        if(!load(bytes.data(),n,p->pos))return negative(-1);
        if(!s.bytes_out(a[1],bytes.data(),n))return s.fail("invalid asset read buffer");
        p->pos+=n;return n;
    }
    if(name=="AAsset_seek"||name=="AAsset_seek64"){
        const std::int64_t off=static_cast<std::int64_t>(a[1]);
        const std::int64_t base=a[2]==0?0:a[2]==1?static_cast<std::int64_t>(p->pos):
                                a[2]==2?static_cast<std::int64_t>(p->asset_size):-1;
        if(base<0 || off < -base || off > static_cast<std::int64_t>(p->asset_size)-base)return negative(-1);
        p->pos=static_cast<std::size_t>(base+off);return p->pos;
    }
    return s.fail("unsupported Android asset call: "+std::string(name));
}
} // namespace swordfare::android
