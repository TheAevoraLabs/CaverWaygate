#include "guest_pthread.h"
#include <array>
#include <cerrno>
#include <cstdlib>
#include <cstdio>

using namespace swordfare::platform;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::abort(); } } while (0)
int main() {
    GuestPthread::Machine guest;
    using Word=GuestPthread::Word;
    constexpr Word addr=0x10000, lock=addr+128;
    CHECK(guest.map_region(addr,4096,{true,true,false}));
    Word current=1;
    unsigned waits=0;
    GuestPthread api(guest,[&]{return current;},[&]{++waits;return true;});
    auto run=[&](const char* name,Word a,Word b=0){
        auto f=api.dispatch(name);
        CHECK(f && guest.write_register(0,a) && guest.write_register(1,b) && (*f)(guest));
        return guest.read_register(0);
    };
    CHECK(run("pthread_attr_init",addr)==0);
    CHECK(api.decode_attr(addr) && !api.decode_attr(addr)->detached);
    CHECK(run("pthread_attr_setdetachstate",addr,1)==0 && api.decode_attr(addr)->detached);
    CHECK(run("pthread_attr_setdetachstate",addr,3)==EINVAL && api.decode_attr(addr)->detached);
    CHECK(run("pthread_attr_destroy",addr)==0 && !api.decode_attr(addr));
    CHECK(!api.dispatch("pthread_join"));
    CHECK(run("pthread_rwlock_rdlock",lock)==0);
    CHECK(run("pthread_rwlock_rdlock",lock)==0);
    CHECK(run("pthread_rwlock_wrlock",lock)==EDEADLK);
    current=2;
    CHECK(run("pthread_rwlock_rdlock",lock)==0);
    CHECK(run("pthread_rwlock_unlock",lock)==0);
    CHECK(run("pthread_rwlock_unlock",lock)==EPERM);
    CHECK(run("pthread_rwlock_wrlock",lock)==lock && waits==1);
    CHECK(run("pthread_rwlock_destroy",lock)==EBUSY);
    current=1;
    CHECK(run("pthread_rwlock_unlock",lock)==0 && run("pthread_rwlock_unlock",lock)==0);
    current=2;
    CHECK(run("pthread_rwlock_wrlock",lock)==0);
    current=3;
    CHECK(run("pthread_rwlock_rdlock",lock)==lock && waits==2);
    current=2;
    CHECK(run("pthread_rwlock_unlock",lock)==0);
    current=3;
    CHECK(run("pthread_rwlock_rdlock",lock)==0 && run("pthread_rwlock_unlock",lock)==0);
    CHECK(run("pthread_rwlock_destroy",lock)==0 && run("pthread_rwlock_init",lock)==0);
    CHECK(run("pthread_rwlock_rdlock",addr+4096)==EINVAL);
}
