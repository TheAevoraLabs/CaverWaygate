// SPDX-License-Identifier: GPL-3.0-only
#define _GNU_SOURCE
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/syscall.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <android/log.h>
#include <GLES/gl.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaExtractor.h>

extern int __cxa_thread_atexit_impl(void (*)(void *),void *,void *);
extern int __cxa_atexit(void (*)(void *),void *,void *);
extern int guest_strerror_r(int,char *,size_t) __asm__("strerror_r");
static int worker_order, main_order;
static pthread_t owner;
static void check(int ok) { if (!ok) abort(); }
static void worker_two(void *p) {
    check(p==&worker_order && pthread_self()==owner && worker_order==0);
    worker_order=2;
}
static void worker_one(void *p) {
    check(p==&worker_order && pthread_self()==owner && worker_order==2);
    worker_order=21;
}
static void pthread_destructor(void *p) {
    check(p==&worker_order && pthread_self()==owner && worker_order==21);
    worker_order=213;
}
static void *work(void *p) {
    pthread_key_t key;
    owner=pthread_self();
    check(!pthread_key_create(&key,pthread_destructor));
    check(!pthread_setspecific(key,&worker_order));
    check(!__cxa_thread_atexit_impl(worker_one,&worker_order,0));
    check(!__cxa_thread_atexit_impl(worker_two,&worker_order,0));
    return p;
}
static void main_first(void *p) { check(p==&main_order && main_order==2); main_order=21; }
static void main_second(void *p) { check(p==&main_order && main_order==0); main_order=2; }
static void process_exit(void *p) {
    check(p==&main_order && main_order==21 && worker_order==213);
    __android_log_print(4,"GuestServices","MEDIA_AND_TLS_OK");
}
#define J(name) __attribute__((visibility("default"))) void Java_com_touchfoo_swordigo_Native_##name(void)
J(setFilesDir) {} J(setCacheDir) {} J(setAssetManager) {} J(handleApplicationLaunch) {}
J(setupNativeInterface) {} J(setApplicationViewSize) {} J(startedRestoringPurchases) {}
J(finishedRestoringPurchases) {} J(applicationDidBecomeActive) {} J(updateApplication) {}
J(drawApplication) {} J(handleApplicationQuit) {}
void Java_com_touchfoo_swordigo_MusicPlayer_initMusicPlayer(void) {}
static void test_virtual_memory(void) {
    const size_t page=4096;
    unsigned char *mem=mmap(0,3*page,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    check(mem!=MAP_FAILED && !mem[0] && !mem[2*page]);
    mem[0]=31; mem[2*page]=17;
    check(!mprotect(mem+page,page,PROT_NONE));
    check(!mprotect(mem+page,page,PROT_READ|PROT_WRITE));
    check(mprotect(mem,page,PROT_READ|PROT_WRITE|PROT_EXEC)==-1 && errno==EACCES);
    check(!munmap(mem+page,page));
    check(mprotect(mem,3*page,PROT_READ)==-1 && errno==ENOMEM);
    mem[0]=47; // failed range protection must leave the neighboring page writable
    void *refill=(void*)syscall(SYS_mmap,mem+page,page,PROT_READ|PROT_WRITE,
        MAP_PRIVATE|MAP_ANONYMOUS|0x100000,-1,0);
    check(refill==mem+page && !mem[page] && mem[0]==47 && mem[2*page]==17);
    check(!syscall(SYS_munmap,mem,3*page));
    mem=mmap(0,page,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    check(mem!=MAP_FAILED);
    mem[1]=42;
    unsigned char *larger=mremap(mem,page,2*page,MREMAP_MAYMOVE);
    check(larger!=MAP_FAILED && larger[1]==42 && !larger[page]);
    check(!munmap(larger,2*page));
}
static pthread_mutex_t condition_mutex=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t condition_gate=PTHREAD_COND_INITIALIZER;
static pthread_cond_t condition_progress=PTHREAD_COND_INITIALIZER;
static int waiting,finished,permits;

static void *condition_worker(void *value) {
    check(!pthread_mutex_lock(&condition_mutex));
    ++waiting;
    check(!pthread_cond_signal(&condition_progress));
    while (!permits) check(!pthread_cond_wait(&condition_gate,&condition_mutex));
    --permits;
    ++finished;
    check(!pthread_cond_signal(&condition_progress));
    check(!pthread_mutex_unlock(&condition_mutex));
    return value;
}

static void test_conditions(void) {
    pthread_t one,two;
    void *result=0;
    check(!pthread_cond_signal(&condition_gate)); // no remembered wake-up
    check(!pthread_create(&one,0,condition_worker,(void*)1));
    check(!pthread_create(&two,0,condition_worker,(void*)2));
    check(!pthread_mutex_lock(&condition_mutex));
    while (waiting!=2) check(!pthread_cond_wait(&condition_progress,&condition_mutex));
    check(pthread_cond_destroy(&condition_gate)==EBUSY);
    permits=1;
    check(!pthread_cond_signal(&condition_gate));
    while (finished!=1) check(!pthread_cond_wait(&condition_progress,&condition_mutex));
    check(permits==0 && finished==1);
    permits=1;
    check(!pthread_cond_broadcast(&condition_gate));
    check(!pthread_mutex_unlock(&condition_mutex));
    check(!pthread_join(one,&result) && result==(void*)1);
    check(!pthread_join(two,&result) && result==(void*)2);
    check(finished==2 && !pthread_cond_destroy(&condition_gate));
    check(pthread_cond_signal(&condition_gate)==EINVAL);
    check(!pthread_cond_init(&condition_gate,0));
    permits=waiting=finished=0;
    check(!pthread_create(&one,0,condition_worker,(void*)1));
    check(!pthread_create(&two,0,condition_worker,(void*)2));
    check(!pthread_mutex_lock(&condition_mutex));
    while (waiting!=2) check(!pthread_cond_wait(&condition_progress,&condition_mutex));
    permits=2;
    check(!pthread_cond_broadcast(&condition_gate));
    check(!pthread_mutex_unlock(&condition_mutex));
    check(!pthread_join(one,&result) && result==(void*)1);
    check(!pthread_join(two,&result) && result==(void*)2);
    check(finished==2 && !pthread_cond_destroy(&condition_gate));
    check(!pthread_cond_destroy(&condition_progress));

    pthread_condattr_t attr;
    check(!pthread_condattr_init(&attr));
    check(!pthread_condattr_setclock(&attr,CLOCK_MONOTONIC));
    check(!pthread_cond_init(&condition_gate,&attr));
    check(!pthread_condattr_destroy(&attr));
    check(!pthread_mutex_lock(&condition_mutex));
    struct timespec deadline,now;
    check(!clock_gettime(CLOCK_MONOTONIC,&deadline));
    deadline.tv_nsec+=10000000;
    if (deadline.tv_nsec>=1000000000) { ++deadline.tv_sec; deadline.tv_nsec-=1000000000; }
    check(pthread_cond_timedwait(&condition_gate,&condition_mutex,&deadline)==ETIMEDOUT);
    check(!clock_gettime(CLOCK_MONOTONIC,&now));
    check(now.tv_sec>deadline.tv_sec || (now.tv_sec==deadline.tv_sec && now.tv_nsec>=deadline.tv_nsec));
    check(!pthread_mutex_unlock(&condition_mutex)); // wait returned owning it
    check(!pthread_cond_destroy(&condition_gate));
    __android_log_print(4,"GuestServices","CONDITION_VARIABLES_OK");
}
J(setupApplication) {
    test_conditions();
    glDisable(GL_SCISSOR_TEST);
    check(glIsEnabled(GL_SCISSOR_TEST)==GL_FALSE);
    glEnable(GL_SCISSOR_TEST);
    check(glIsEnabled(GL_SCISSOR_TEST)==GL_TRUE);
    glDisable(GL_SCISSOR_TEST);
    FILE *save=fopen("files/guest-condition-fixture.save","wb");
    check(save && fwrite("ok",1,2,save)==2 && !fflush(save));
    const int save_fd=fileno(save);
    check(save_fd>=3 && !fsync(save_fd) && !fclose(save));
    check(fsync(save_fd)==-1 && errno==EBADF);
    time_t tick=1700000000;
    struct tm calendar;
    check(localtime_r(&tick,&calendar)==&calendar && calendar.tm_year==123 &&
          calendar.tm_mon==10 && calendar.tm_mday>=13 && calendar.tm_mday<=15);
    srand(1729);
    const int first_random=rand(),second_random=rand();
    srand(1729);
    check(rand()==first_random && rand()==second_random);
    char errtext[128];
    errno=EBUSY;
    check(!guest_strerror_r(EINVAL,errtext,sizeof errtext) && errtext[0] && errno==EBUSY);
    check(guest_strerror_r(EINVAL,errtext,1)==ERANGE && errtext[0]=='\0');
    test_virtual_memory();
    check(socket(AF_INET,SOCK_STREAM,0)==-1 && errno==EAFNOSUPPORT);
    sigset_t set;
    unsigned long mask; check(!sigfillset(&set)); memcpy(&mask,&set,sizeof mask); check(mask==~0ul);
    check(!sigemptyset(&set)); memcpy(&mask,&set,sizeof mask); check(mask==0);
    check(sigaltstack(0,0)==-1 && errno==ENOSYS);
    check(sigaction(SIGSEGV,0,0)==-1 && errno==ENOSYS);
    check(raise(SIGSEGV)==-1 && errno==ENOSYS);
    const char *lang=getenv("LANG");
    check(lang && !strcmp(lang,"C.UTF-8") && getenv("LANG")==lang);
    const char *tmp=getenv("TMPDIR");
    check(tmp && !strcmp(tmp,"/data/user/0/com.touchfoo.swordigo/cache"));
    check(!getenv("SWORDF_TEST_HOST_SENTINEL") && !getenv("CAVER_MOD_TRACE"));
    unsigned char random_sample[32];
    check(syscall(SYS_getrandom,random_sample,sizeof random_sample,0)==sizeof random_sample);
    check(syscall(SYS_getrandom,(void*)1,32,0)==-1 && errno==EFAULT);
    check(syscall(SYS_getrandom,random_sample,sizeof random_sample,0x4000)==-1 && errno==EINVAL);
    pthread_t thread;
    void *value=0;
    check(!strcmp(AMEDIAFORMAT_KEY_COLOR_FORMAT,"color-format"));
    check(!strcmp(AMEDIAFORMAT_KEY_MIME,"mime"));
    check(!AMediaExtractor_new());
    check(!AMediaCodec_createDecoderByType("video/avc"));
    check(AMediaCodec_start(0)==AMEDIA_ERROR_UNSUPPORTED);
    check(!pthread_create(&thread,0,work,&main_order));
    check(!pthread_join(thread,&value) && value==&main_order && worker_order==213);
    check(!__cxa_atexit(process_exit,&main_order,0));
    check(!__cxa_thread_atexit_impl(main_first,&main_order,0));
    check(!__cxa_thread_atexit_impl(main_second,&main_order,0));
}
