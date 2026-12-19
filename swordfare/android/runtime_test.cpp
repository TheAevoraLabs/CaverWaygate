#include "runtime.h"
#include "device_profile.h"
#include <cassert>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace swordfare::android;
int main(int argc,char** argv){
    assert(argc==2);
    const std::filesystem::path dir(argv[1]);
    std::filesystem::create_directories(dir/"resources");
    std::ofstream(dir/"resources"/"sample") << "abc123";
    std::ofstream(dir.parent_path()/"outside") << "secret";
    std::filesystem::create_symlink(dir.parent_path()/"outside",dir/"escaped");
    std::array<unsigned char,0x10000> mem{};
    auto read=[&](Word a,void* p,size_t n){
        if(a>mem.size()||n>mem.size()-a)return false;
        std::memcpy(p,mem.data()+a,n);return true;
    };
    auto write=[&](Word a,const void* p,size_t n){
        if(a>mem.size()||n>mem.size()-a)return false;
        std::memcpy(mem.data()+a,p,n);return true;
    };
    auto copy=[&](Word a,const char* s){assert(write(a,s,std::strlen(s)+1));};
    auto put=[&](Word a,Word v){
        for(unsigned i=0;i<8;++i)mem.at(a+i)=static_cast<unsigned char>(v>>(8*i));
    };
    auto get=[&](Word a){
        Word v=0;for(unsigned i=0;i<8;++i)v|=Word(mem.at(a+i))<<(8*i);
        return v;
    };
    constexpr Word env=0x40,vm=0x48;
    Runtime rt({read,write},{env,vm,0x4000,0x8000},dir);
    assert(rt.vm(6,{vm,0x50,0x00010006})==0 && get(0x50)==env);
    assert(rt.vm(6,{vm,0x50,0x2345})==static_cast<Word>(-3));
    assert(rt.jni(219,{env,0x50})==0 && get(0x50)==vm);

    constexpr char native[]="com/touchfoo/swordigo/Native";
    Word klass=rt.register_class(native);
    copy(0x70,native);Word guestClass=rt.jni(6,{env,0x70}).value();
    assert(guestClass!=klass && rt.jni(24,{env,klass,guestClass})==1);
    Word object=rt.register_object(klass);
    assert(rt.jni(24,{env,klass,rt.jni(31,{env,object}).value()})==1);
    Word string=rt.make_string("music/house");
    assert(rt.jni(168,{env,string})==11);
    Word stringCopy=rt.jni(169,{env,string,0x90}).value();
    assert(mem[0x90]==1 && !std::strcmp(reinterpret_cast<const char*>(mem.data()+stringCopy),"music/house"));
    assert(rt.jni(170,{env,string,stringCopy})==0);
    assert(!rt.jni(170,{env,string,stringCopy}));
    // Original Native.textInputTextDidChange does not release its UTF
    // chars. Repeated updates must still use the same scoped scratch.
    for (int i=0;i<300;++i) {
        std::string value(512,'x');
        constexpr Word scratch=0xc100;
        const Word transient=rt.begin_text_callback(value,scratch,1025);
        assert(transient && rt.string_value(transient)==value);
        assert(!rt.begin_text_callback("nested",scratch,1025));
        assert(!rt.jni(21,{env,transient}));
        assert(rt.jni(169,{env,transient,0x90})==scratch);
        assert(!std::memcmp(mem.data()+scratch,value.c_str(),value.size()+1));
        if (i%2) assert(rt.jni(170,{env,transient,scratch})==0);
        rt.end_text_callback(transient);
        assert(!rt.string_value(transient));
        assert(!rt.jni(169,{env,transient,0}));
    }
    copy(0xb0,"roundtrip");
    assert(rt.string_value(rt.jni(167,{env,0xb0}).value())=="roundtrip");

    assert(rt.register_method(klass,"isGoogleGameServicesAvailable","()Z",true,
        [](Word,const std::vector<Word>& args)->Result{assert(args.empty()); return 0;}));
    copy(0xd0,"isGoogleGameServicesAvailable");copy(0xf0,"()Z");
    Word service=rt.jni(113,{env,guestClass,0xd0,0xf0}).value();
    assert(rt.jni(117,{env,guestClass,service})==0 && rt.jni(118,{env,guestClass,service})==0);
    assert(!rt.jni(37,{env,object,service}));
    assert(rt.register_method(klass,"setVolume","(F)V",false,
        [&](Word r,const std::vector<Word>& args)->Result{
            assert(r==object && args.size()==1);
            const auto bits=static_cast<std::uint32_t>(args[0]);
            float f;std::memcpy(&f,&bits,4);assert(std::abs(f-0.25f)<0.000001f);
            return 0;
        }));
    copy(0x100,"setVolume");copy(0x110,"(F)V");
    Word volume=rt.jni(33,{env,guestClass,0x100,0x110}).value();
    double d=0.25;Word bits;std::memcpy(&bits,&d,8);
    put(0x130,0x200);put(0x138,0x300);put(0x140,0x500);
    put(0x148,Word{0xfffffff0}<<32);put(0x4f0,bits);
    assert(rt.jni(62,{env,object,volume,0x130})==0);
    put(0x180,0x3e800000);assert(rt.jni(63,{env,object,volume,0x180})==0);
    assert(!rt.jni(61,{env,object,volume,0x180}));

    Word bytes=rt.jni(176,{env,4}).value();
    copy(0x530,"xyz");
    assert(rt.jni(208,{env,bytes,1,2,0x530})==0);
    assert(rt.jni(200,{env,bytes,1,2,0x540})==0 && mem[0x540]=='x' && mem[0x541]=='y');
    assert(!rt.jni(200,{env,bytes,3,2,0x540}));

    const Word manager=rt.asset_manager();
    assert(rt.asset("AAssetManager_fromJava",{env,manager})==manager);
    copy(0x600,"resources/sample");
    Word file=rt.asset("AAssetManager_open",{manager,0x600,2}).value();
    assert(file && rt.asset("AAsset_getLength64",{file})==6);
    assert(rt.asset_io_stats().opens==1 && rt.asset_io_stats().bytes_read==0);
    auto sample=dir/"resources"/"sample";
    // Replace the path after open: reads still target the original pinned file.
    std::filesystem::rename(sample,dir/"resources"/"previous");
    std::ofstream(sample)<<"new!";
    assert(rt.asset("AAsset_getRemainingLength64",{file})==6);
    assert(rt.asset("AAsset_read",{file,0x640,2})==2 && mem[0x640]=='a');
    assert(rt.asset("AAsset_seek64",{file,static_cast<Word>(-1),2})==5);
    assert(rt.asset("AAsset_read",{file,0x640,4})==1 && mem[0x640]=='3');
    Word assetCopy=rt.asset("AAsset_getBuffer",{file}).value();
    assert(rt.asset("AAsset_getBuffer",{file})==assetCopy && !std::memcmp(mem.data()+assetCopy,"abc123",6));
    assert(rt.asset_io_stats().bytes_read==9 && rt.asset_io_stats().materializations==1);
    std::filesystem::rename(dir/"resources"/"previous",sample);
    assert(!rt.asset("AAsset_openFileDescriptor",{file,0x660,0x668}));
    rt.set_asset_fd_opener([&](const std::filesystem::path& p)->std::optional<int>{
        assert(p==std::filesystem::canonical(dir/"resources"/"sample"));
        return 7;
    });
    assert(rt.asset("AAsset_openFileDescriptor",{file,0x660,0x668})==7);
    assert(rt.asset_io_stats().bytes_read==9);
    assert(get(0x660)==0 && get(0x668)==6);
    assert(rt.asset("AAsset_close",{file})==0 && !rt.asset("AAsset_read",{file,0x640,1}));
    copy(0x600,"../outside");assert(rt.asset("AAssetManager_open",{manager,0x600,2})==0);
    copy(0x600,"escaped");assert(rt.asset("AAssetManager_open",{manager,0x600,2})==0);
    assert(!rt.jni(2000,{env}) && !rt.diagnostic().empty());
    const auto native_klass=rt.register_class("com/touchfoo/swordigo/Native");
    assert(rt.register_null_static_object(native_klass,"mainActivity","Ljava/lang/Object;"));
    assert(!rt.register_null_static_object(native_klass,"mainActivity","Ljava/lang/Object;"));
    copy(0x600,"mainActivity");copy(0x680,"Ljava/lang/Object;");
    const auto activity=rt.jni(144,{env,native_klass,0x600,0x680}).value();
    assert(rt.jni(145,{env,native_klass,activity})==0);
    assert(!rt.jni(150,{env,native_klass,activity}));
    assert(rt.register_device_profile());
    copy(0x600,"android/os/Build$VERSION");
    const auto version=rt.jni(6,{env,0x600}).value();
    copy(0x600,"SDK_INT");copy(0x680,"I");
    const auto sdk=rt.jni(144,{env,version,0x600,0x680}).value();
    assert(rt.jni(150,{env,version,sdk})==29);
    assert(!rt.jni(145,{env,version,sdk}));
    copy(0x600,"RELEASE");copy(0x680,"Ljava/lang/String;");
    const auto release=rt.jni(144,{env,version,0x600,0x680}).value();
    assert(rt.string_value(rt.jni(145,{env,version,release}).value()).value()=="10");
    assert(device::property("ro.arch")=="arm64" && device::property("ro.product.cpu.abi")=="arm64-v8a");
    assert(device::property("ro.serialno").empty() && device::property("ro.build.fingerprint").empty());
    const auto global=dir/"global";
    const auto mod=dir/"mods"/"selected";
    std::filesystem::create_directories(global/"resources");
    std::filesystem::create_directories(mod/"resources");
    std::ofstream(global/"resources"/"sample")<<"global";
    std::ofstream(mod/"resources"/"sample")<<"masked";
    std::ofstream(mod/"resources"/"modonly")<<"mod";
    std::ofstream(dir/"resources"/"stockonly")<<"stock";
    std::ofstream(dir/"resources"/"shadow")<<"stock";
    std::ofstream(global/"plain")<<"ignore me";
    std::ofstream(dir/"plain")<<"plain";
    std::filesystem::create_symlink(mod/"resources"/"modonly",global/"resources"/"shadow");
    std::filesystem::create_symlink(mod/"resources",global/"resources"/"subdir");
    Runtime layered({read,write},{env,vm,0x1000,0x8000},dir,{global,mod});
    const auto lm=layered.asset_manager();
    std::filesystem::path verified;
    layered.set_asset_fd_opener([&](const auto& p)->std::optional<int>{verified=p;return 8;});
    auto open=[&](const char* name) {
        copy(0x600,name);
        return layered.asset("AAssetManager_open",{lm,0x600,2}).value();
    };
    auto check_asset=[&](const char* name,const char* text,const auto& from) {
        const auto handle=open(name);
        assert(handle);
        const auto size=std::strlen(text);
        assert(layered.asset("AAsset_read",{handle,0x640,size})==size);
        assert(std::memcmp(mem.data()+0x640,text,size)==0);
        assert(layered.asset("AAsset_openFileDescriptor64",{handle,0x660,0x668})==8);
        assert(verified==std::filesystem::canonical(from)/name);
        assert(layered.asset("AAsset_close",{handle})==0);
    };
    check_asset("resources/sample","global",global);
    check_asset("resources/modonly","mod",mod);
    check_asset("resources/stockonly","stock",dir);
    check_asset("plain","plain",dir);
    assert(open("resources/shadow")==0 && open("resources/subdir/modonly")==0);
    assert(open("resources/../plain")==0 && open("/etc/passwd")==0);
    Runtime direct({read,write},{env,vm,0x4000,0x8000},dir/"resources",{},true);
    auto open_direct=[&](const char* name) {
        copy(0x600,name);
        return direct.asset("AAssetManager_open",{direct.asset_manager(),0x600,2}).value();
    };
    const Word shared=open_direct("resources/sample");
    assert(shared && direct.asset("AAsset_getLength64",{shared})==6);
    assert(open_direct("sample")==0 && open_direct("resources/../plain")==0);
    assert(direct.asset("AAsset_close",{shared})==0);
    AssetOverlays instance;
    instance.instance_roots={mod,global};
    Runtime ordered({read,write},{env,vm,0x4000,0x8000},dir/"resources",instance,true);
    auto check_layer=[&](const char* name,const char* expected) {
        copy(0x600,name);
        const auto handle=ordered.asset("AAssetManager_open",{ordered.asset_manager(),0x600,2}).value();
        assert(handle);
        const auto size=std::strlen(expected);
        assert(ordered.asset("AAsset_read",{handle,0x640,size})==size);
        assert(std::memcmp(mem.data()+0x640,expected,size)==0);
        assert(ordered.asset("AAsset_close",{handle})==0);
    };
    check_layer("resources/sample","masked");
    check_layer("resources/modonly","mod");
    check_layer("resources/stockonly","stock");
    assert(ordered.asset_overlay_hits()==2);
    const auto bad_root=dir/"linked-overlay";
    std::filesystem::create_directory_symlink(mod,bad_root);
    bool rejected=false;
    try {Runtime invalid({read,write},{env,vm,0x1000,0x8000},dir,{bad_root,{}});}
    catch(const std::invalid_argument&) {rejected=true;}
    assert(rejected);
    std::cout<<"Android shim standalone JNI/VM/asset tests passed\n";
}
