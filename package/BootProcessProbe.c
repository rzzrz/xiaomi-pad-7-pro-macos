// SPDX-License-Identifier: BSD-2-Clause-Patent
// Process traversal can wait in proc_iterate despite the bounded thread scan.
// Run capture only in its separate worker. The display takes a nonblocking copy
// of the last complete result; never expose an in-progress row to the renderer.
#include <kern/task.h>
#include <kern/thread.h>
#include <kern/simple_lock.h>
#include <machine/machine_routines.h>
#include <arm/thread.h>
#include <string.h>
#include <pexpert/pexpert.h>
#include <kern/misc_protos.h>
// Exact private process ABI from this source revision's proc.h/proc_internal.h.
// Do not mix BSD and Mach-private header type universes in one translation unit.
struct proc;typedef struct proc *proc_t;
char *proc_best_name(proc_t);
int proc_pid(proc_t);
task_t proc_task(proc_t);
void proc_iterate(unsigned,int (*)(proc_t,void *),void *,int (*)(proc_t,void *),void *);
#define PROC_RETURNED 0
#define PROC_ALLPROCLIST (1U<<0)
#define PROC_NOWAITTRANS (1U<<2)
char boot_process_rows[10][120];
#if MUYU_LINK_BOOT_UI_TRACE
#define BOOT_UI_LINKAGE
#define BOOT_UI_AVAILABLE(callback) (true)
#else
#define BOOT_UI_LINKAGE __attribute__((weak_import))
#define BOOT_UI_AVAILABLE(callback) (callback)
#endif
extern void boot_ui_trace_begin(void) BOOT_UI_LINKAGE;
extern void boot_ui_trace_task(task_t,unsigned,int,const char *,unsigned,proc_t) BOOT_UI_LINKAGE;
extern void boot_ui_trace_publish(void) BOOT_UI_LINKAGE;

volatile unsigned boot_process_passes,boot_process_seen;
volatile unsigned boot_process_attempts,boot_process_busy;
// WindowServer first-thread trap registers (sampled in sched_lock only — never copyinmap or
// ipc_space_lock under task_lock; that deadlocked the capture worker in r21/r22).
uint64_t muyu_ws_msg[10];
uint32_t muyu_ws_msg_hdr[16];
volatile uint32_t muyu_ws_msg_state;
static char capture_rows[10][120],published_rows[10][120];
static unsigned capture_seen,capture_passes,published_passes,published_seen,publish_lock;
static unsigned chrono_focus_initialized;
static char focus_name[32],focus2_name[32],focus3_name[32],focus4_name[32];
static unsigned trace_slot[10]={0,1,1};
static const char *targets[]={"launchd","backboardd","SpringBoard","PreBoard","runningboardd","lsd","keybagd","cfprefsd","containermanagerd","kernel_task"};
static int selected(proc_t p,void *arg) {
 (void)arg;
 const char *name=proc_best_name(p);
 for(unsigned i=0;i<10;++i)if(!strcmp(name,targets[i]))return 1;
 return proc_pid(p)==0;
}
static int capture(proc_t p,void *arg) {
 (void)arg;
 const char *name=proc_best_name(p);unsigned index=10;
 for(unsigned i=0;i<10;++i)if(!strcmp(name,targets[i])){index=i;break;}
 if(proc_pid(p)==0)index=9;
 if(index==10)return PROC_RETURNED;
 task_t task=proc_task(p);
 if(!task || !task_lock_try(task)) {
  snprintf(capture_rows[index],120,"%.18s p%d task unavailable/busy",name,proc_pid(p));return PROC_RETURNED;
 }
 unsigned count=0,running=0,waiting=0,busy=0,state=0,sampled=0;int priority=0;
 uint64_t wait=0,continuation=0,userPC=0;
 thread_t thread;
 queue_iterate(&task->threads,thread,thread_t,task_threads){
  if(count++>=128)break;
  bool irq=ml_set_interrupts_enabled(false);
  if(!simple_lock_try(&thread->sched_lock,&thread_lck_grp)){++busy;ml_set_interrupts_enabled(irq);continue;}
  unsigned flags=(unsigned)thread->state;
  running+=(flags&TH_RUN)!=0;waiting+=(flags&TH_WAIT)!=0;
  bool take=count==1;
  if(index==9){char tn[64]={};thread_get_thread_name(thread,tn);take=!strcmp(tn,"VM_pageout_scan");}
  if(take){
   sampled=1;state=flags;priority=thread->sched_pri;wait=thread->wait_event;
   continuation=(uint64_t)thread->continuation;
   if(thread->machine.upcb)userPC=(uint64_t)get_saved_state_pc(thread->machine.upcb);
   if(!strcmp(name,"WindowServer")&&thread->machine.upcb&&is_saved_state64(thread->machine.upcb)
      &&!__atomic_load_n(&muyu_ws_msg_state,__ATOMIC_ACQUIRE)){
    for(unsigned r=0;r<8;++r)muyu_ws_msg[r]=(uint64_t)get_saved_state_reg(thread->machine.upcb,r);
    muyu_ws_msg[8]=(uint64_t)get_saved_state_pc(thread->machine.upcb);
    muyu_ws_msg[9]=(uint64_t)get_saved_state_sp(thread->machine.upcb);
    __atomic_store_n(&muyu_ws_msg_state,1,__ATOMIC_RELEASE);
   }
  }
  thread_unlock(thread);ml_set_interrupts_enabled(irq);
 }
 unsigned total=(unsigned)task->thread_count,slide=task->task_shared_region_slide;task_unlock(task);
 snprintf(capture_rows[index],120,"%.15s p%d n%u r%u w%u b%u t%u s%x/%d W%llx C%llx U%llx +%x",
  targets[index],proc_pid(p),total,running,waiting,busy,sampled,state,priority,wait,continuation,userPC,slide);
 if(trace_slot[index] && BOOT_UI_AVAILABLE(boot_ui_trace_task))boot_ui_trace_task(task,index,proc_pid(p),name,slide,p);
 capture_seen=capture_seen+1;return PROC_RETURNED;
}
void boot_process_capture(void) {
 // Exactly one capture worker. Refuse reentry without waiting or modifying its
 // partial results, including in host failure-injection checks.
 if(__atomic_exchange_n(&boot_process_busy,1,__ATOMIC_ACQUIRE))return;
 __atomic_fetch_add(&boot_process_attempts,1,__ATOMIC_RELAXED);
 if(!chrono_focus_initialized) {
  unsigned focus=0;PE_parse_boot_argn("boot-ui-chrono",&focus,sizeof(focus));
  if(focus==1){targets[1]="chronod";targets[3]="backboardd";}
  // boot-ui-focus=<process> replaces the sampled second slot; the chronod flag above stays as a fallback.
  if(PE_parse_boot_argn("boot-ui-focus",focus_name,sizeof(focus_name)) && focus_name[0]) {
   focus_name[sizeof(focus_name)-1]=0;targets[1]=focus_name;targets[3]="backboardd";
#if MUYU_LINK_BOOT_UI_TRACE
   if(!strcmp(focus_name,"lsd")) {
    targets[3]="containermanagerd";targets[4]="containermanagerd_system";
    trace_slot[3]=trace_slot[4]=1;
    targets[8]="backboardd";
   }
#endif
  }
  // boot-ui-focus2=<process> likewise replaces the third slot (normally SpringBoard, role S).
  if(PE_parse_boot_argn("boot-ui-focus2",focus2_name,sizeof(focus2_name)) && focus2_name[0]) {
   focus2_name[sizeof(focus2_name)-1]=0;targets[2]=focus2_name;
  }
  // boot-ui-focus3/4 add two more traced slots (replacing the PreBoard/runningboardd rows).
  if(PE_parse_boot_argn("boot-ui-focus3",focus3_name,sizeof(focus3_name)) && focus3_name[0]) {
   focus3_name[sizeof(focus3_name)-1]=0;targets[3]=focus3_name;trace_slot[3]=1;
  }
  if(PE_parse_boot_argn("boot-ui-focus4",focus4_name,sizeof(focus4_name)) && focus4_name[0]) {
   focus4_name[sizeof(focus4_name)-1]=0;targets[4]=focus4_name;trace_slot[4]=1;
  }
  chrono_focus_initialized=1;
 }
 for(unsigned i=0;i<10;++i)snprintf(capture_rows[i],120,"%.17s: absent from this process pass",targets[i]);
 capture_seen=0;
 if(BOOT_UI_AVAILABLE(boot_ui_trace_begin))boot_ui_trace_begin();
 // No waiting for exec/exit transitions; callouts run outside proc_list_lock.
 proc_iterate(PROC_ALLPROCLIST|PROC_NOWAITTRANS,capture,NULL,selected,NULL);
 if(BOOT_UI_AVAILABLE(boot_ui_trace_publish))boot_ui_trace_publish();
 ++capture_passes;
 if(!__atomic_exchange_n(&publish_lock,1,__ATOMIC_ACQUIRE)) {
  memcpy(published_rows,capture_rows,sizeof(published_rows));
  published_passes=capture_passes;published_seen=capture_seen;
  __atomic_store_n(&publish_lock,0,__ATOMIC_RELEASE);
 }
 __atomic_store_n(&boot_process_busy,0,__ATOMIC_RELEASE);
}
void boot_process_snapshot(void) {
 // One reader: the diagnostic monitor. Never allocate, walk processes or wait
 // for the worker; leave the previous complete display snapshot if it is busy.
 if(__atomic_exchange_n(&publish_lock,1,__ATOMIC_ACQUIRE))return;
 memcpy(boot_process_rows,published_rows,sizeof(boot_process_rows));
 boot_process_passes=published_passes;boot_process_seen=published_seen;
 __atomic_store_n(&publish_lock,0,__ATOMIC_RELEASE);
}

// Round 25: user-space FP chain snapshot WITHOUT copyinmap under locks (r21 deadlocked on that).
// This function takes and releases task_lock/sched_lock only to copy frozen user registers out.
// Caller runs in its own kernel thread and walks frames with copyinmap AFTER all locks are released.
struct muyu_th_snap {
 uint64_t task,map,sp,fp,pc,lr,slide,state;
 uint32_t pid,slot,thidx,pad;
};
static unsigned snap_target_slot(proc_t p) {
 const char *n=proc_best_name(p);
 if(!strcmp(n,"WindowServer"))return 0;
 if(!strcmp(n,"loginwindow"))return 1;
 if(!strcmp(n,"bluetoothd"))return 2;
 return 99;
}
struct snap_ctx { struct muyu_th_snap *out; unsigned cap,count; };
static int snap_proc_cb(proc_t p,void *arg) {
 struct snap_ctx *c=(struct snap_ctx *)arg;
 unsigned slot=snap_target_slot(p);
 if(slot==99)return PROC_RETURNED;
 task_t task=proc_task(p);
 if(!task || !task_lock_try(task))return PROC_RETURNED;
 uint64_t slide=task->task_shared_region_slide, map=(uint64_t)task->map;
 unsigned thidx=0;
 thread_t thread;
 queue_iterate(&task->threads,thread,thread_t,task_threads){
  if(thidx>=6 || c->count>=c->cap)break;
  unsigned cur=thidx++;
  if(!thread->machine.upcb || !is_saved_state64(thread->machine.upcb))continue;
  bool irq=ml_set_interrupts_enabled(false);
  if(!simple_lock_try(&thread->sched_lock,&thread_lck_grp)){ml_set_interrupts_enabled(irq);continue;}
  struct muyu_th_snap *o=&c->out[c->count];
  o->task=(uint64_t)task; o->map=map; o->slide=slide; o->pid=(uint32_t)proc_pid(p);
  o->slot=slot; o->thidx=cur; o->pad=0;
  o->sp=(uint64_t)get_saved_state_sp(thread->machine.upcb);
  o->fp=(uint64_t)get_saved_state_fp(thread->machine.upcb);
  o->pc=(uint64_t)get_saved_state_pc(thread->machine.upcb);
  o->lr=(uint64_t)get_saved_state_lr(thread->machine.upcb);
  o->state=(uint64_t)thread->state;
  thread_unlock(thread);ml_set_interrupts_enabled(irq);
  ++c->count;
 }
 task_unlock(task);
 return PROC_RETURNED;
}
static int snap_filter_cb(proc_t p,void *arg) {
 (void)arg;
 return snap_target_slot(p)!=99 ? 1 : 0;
}
unsigned muyu_focus_thread_snapshot(struct muyu_th_snap *out,unsigned maxOut) {
 if(!out || !maxOut)return 0;
 struct snap_ctx c={out,maxOut,0};
 proc_iterate(PROC_ALLPROCLIST|PROC_NOWAITTRANS,snap_proc_cb,&c,snap_filter_cb,NULL);
 return c.count;
}
extern int copyinmap(unsigned long long map,unsigned long long fromaddr,void *todata,unsigned long length);

struct muyu_user_thread_frames {
 uint32_t pid,slot,thidx,nframes;
 uint64_t pc,lr,sp,fp,slide,state;
 uint64_t ret[14];
};
struct muyu_user_frames_buf {
 uint32_t count;
 uint64_t buildTime;
 struct muyu_user_thread_frames th[18];
};
struct muyu_user_frames_buf muyu_user_frames_data;
static struct muyu_th_snap snap_arr[18];

void muyu_user_stacks_update(void) {
 struct muyu_user_frames_buf tmp;
 memset(&tmp,0,sizeof(tmp));
 unsigned n=muyu_focus_thread_snapshot(snap_arr,18);
 if(n>18)n=18;
 // Locks are already released inside muyu_focus_thread_snapshot; safe to fault/copy user stack memory here.
 for(unsigned i=0;i<n && tmp.count<18;++i) {
  const struct muyu_th_snap *s=&snap_arr[i];
  struct muyu_user_thread_frames *t=&tmp.th[tmp.count];
  t->pid=s->pid; t->slot=(uint32_t)s->slot; t->thidx=(uint32_t)s->thidx;
  t->pc=s->pc; t->lr=s->lr; t->sp=s->sp; t->fp=s->fp; t->slide=s->slide; t->state=s->state;
  unsigned long long fp=s->fp;
  unsigned k=0;
  while(k<14 && fp && (fp&0xfULL)==0 && fp>=s->sp && fp-s->sp<0x800000ULL) {
   unsigned long long fr[2]={0,0};
   if(copyinmap((unsigned long long)s->map,fp,fr,16)!=0)break;
   unsigned long long nextfp=fr[0], retlr=fr[1]&0x0000ffffffffffffULL;
   t->ret[k++]=retlr;
   if(nextfp<=fp || nextfp-fp>0x100000ULL)break;
   fp=nextfp;
  }
  t->nframes=k;
  ++tmp.count;
 }
 memcpy(&muyu_user_frames_data,&tmp,sizeof(tmp));
}
