// Kernel object types shared by kernel.c and the IPC/service layer.
#pragma once
#include <setjmp.h>

#include "rt.h"

#define STACK_BASE (GUEST_ORIGIN + 0x200000000ull)
#define STACK_SIZE 0x0040000000ull

typedef enum { KOBJ_THREAD = 1, KOBJ_EVENT, KOBJ_SESSION, KOBJ_SHMEM, KOBJ_TMEM } KType;
typedef enum { WAIT_NONE = 0, WAIT_MUTEX, WAIT_CONDVAR, WAIT_ARBITER } WaitKind;

typedef struct KObject {
    KType type;
    int refs;
    bool signaled;
} KObject;

typedef KObject KEvent;

struct KThread {
    KObject obj;  // signaled when the thread exits
    Cpu cpu;
    pthread_t host;
    uint64_t entry, tlr, id;
    uint32_t handle;
    int prio, core;
    bool cancel, in_sync_wait;
    // wait state (protected by g_klock)
    WaitKind wait_kind;
    uint64_t wait_addr, wait_mutex;
    uint32_t wait_tag, wait_result;
    KThread *wnext;
    KThread *snext;        // in WaitSynchronization (g_syncwaiters)
    pthread_cond_t cond;   // each thread sleeps on its own condition; wakers signal it directly
    uint64_t deadline;     // a timed wait's end, plat_now_ns() (Windows: kernel.c alarm_wait); 0: none
    // in-place reboot (kernel_stop_threads): thread_main's setjmp point, where the thread unwinds to and ends
    jmp_buf unwind;
    bool started, finished;
    bool is_main;          // the game's main thread (kernel_create_main_thread)
    bool joined;           // its host thread was joined (threads_reap; a reboot joins the rest)
    bool want_core;        // waiting for its core (kernel.c "cores"); core: -1 = not pinned
    uint32_t last_svc;     // (diagnostics: kernel_dump_threads)
    KThread *anext;        // every thread of this boot (g_klock)
};

typedef struct KSharedMem {
    KObject obj;
    uint64_t size, guest_addr;  // guest_addr: where the guest mapped it (0 if not mapped)
    void (*on_map)(struct KSharedMem *s);  // HLE owner fills initial contents
    void *owner;
} KSharedMem;

KSharedMem *kernel_create_shared_memory(uint64_t size, void (*on_map)(KSharedMem *), uint32_t *handle);

typedef struct {
    KObject obj;
    uint64_t addr, size;
} KTransferMem;

extern pthread_mutex_t g_klock;
extern KThread *g_waitlist;

KObject *handle_get(uint32_t h);
uint32_t kernel_new_handle(KObject *o);
void kernel_signal(KObject *o);  // caller holds g_klock
KEvent *kernel_create_event_pair(uint32_t *writable, uint32_t *readable);
KThread *kernel_current_thread(void);
// Around a host wait inside a service (sockets, TLS): the calling thread's core is free meanwhile
void kernel_host_wait_begin(void);
void kernel_host_wait_end(void);
// Around the handler of a request to a file system object (runtime/ipc.c): the same, unless RECOMP_IPC_KEEPS_CORE
bool kernel_ipc_core_away(void);
void kernel_ipc_core_back(bool away);
void kernel_ipc_note(const char *name);  // the service object a request goes to (the [ipcstat] line, kernel.c)
uint64_t kernel_heap_size(void);  // bytes from HEAP_BASE set by SetHeapSize
