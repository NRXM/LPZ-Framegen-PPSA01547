/* (50) HOOK OF THE LIST SUBMISSION (the game's sceAgcDriverSubmitDcb, GOT GB_GOT_SUBMIT).
 * Code (sub.c) and data live at the end of the staging area (stg + MH_SUB_OFF), which the injector makes executable.
 * Phase 1 (diagnostics): every list the game submits is walked through (with the sub-lists called by IB) looking for
 *   - image descriptors of the game's vectors (who READS the vectors in the frame);
 *   - the initialization of the vectors' memory (buffer V# in COMPUTE_USER_DATA_0 = 0x240) = temporary memory changing its owner.
 * Nothing in the list is changed. */
#pragma once
#include <stdint.h>
#define MH_SUB_OFF   0xF0000ULL            /* stg + 0xF0000: code (up to 0x6000) and then the data */
#define MH_SUB_DATA  0xF6000ULL
#define MH_STG_XFER  0xF0000ULL            /* what is left for the injector's copies */
#define MH_SUBMIT_GOT (0x400000ULL + GB_GOT_SUBMIT)   /* sceAgcDriverSubmitDcb (NID UglJIZjGssM) */
#define MH_ACB_GOT    (0x400000ULL + GB_GOT_ACB)   /* sceAgcDriverSubmitAcb (NID gSRnr79F8tQ) */
#define MH_SHR_GOT    (0x400000ULL + GB_GOT_SHR)   /* (52) sceAgcCbSetShRegisterRangeDirect(cb, reg, values, n): the engine writes the registers here */
#define SUB_RING 64
#define SUB_MARK 8
struct sub_ent {
  uint64_t frame;                 /* s->calls at submission time (screen flips already done) */
  uint64_t words;                 /* address of the submitted list */
  uint32_t count, total;          /* words of the list; words walked through including the sub-lists */
  uint32_t ndesc, ninit, nib, nbad;   /* descriptors of the vectors; memory initializations; IBs followed; odd packets */
  uint32_t desc_pos[SUB_MARK], init_pos[SUB_MARK];   /* position (words walked) of the first finds */
  uint32_t last_desc, last_disp;  /* last position with a descriptor of the vectors; last DISPATCH/DRAW before it + after */
  uint32_t ndisp, pad;
  uint64_t raw[4];                /* (51f) the structure the game passed, raw */
};
struct sub_area {
  uint64_t magic;                 /* SUB_MAGIC once the injector has filled it in */
  uint64_t fn_orig;               /* the real sceAgcDriverSubmitDcb */
  uint32_t on, vec_w0;            /* on: 1 = walk through; vec_w0 = word 0 of the vectors' descriptor (base >> 8) */
  uint32_t vb_lo, vb_hi;          /* base of the vectors (bytes): low / high part (V# of the buffer) */
  uint64_t n;                     /* submissions seen */
  uint64_t max_words;             /* limit per submission (safety) */
  struct sub_ent ring[SUB_RING];
  uint64_t acb_fn, acb_n, acb_last[6];
  uint64_t lo, hi;                /* (51g) readable range (process map) in which the lists may be walked beyond the count */
  uint32_t nchain, pad2;
  /* (52) reinitialization of the vectors' memory seen while RECORDING (CPU): sceAgcCbSetShRegisterRangeDirect(reg 0x240, V# of the vectors) */
  uint64_t shr_fn, shr_calls, shr_hits, shr_frame_last, shr_cb[6];
  uint32_t shr_reg_last, shr_n_last, shr_per_frame[16], shr_hit_idx[16], shr_cur, shr_hit_cur;
  uint64_t shr_frame;   /* (51f) sceAgcDriverSubmitAcb: original, calls, last arguments */
  /* (53) VECTOR COPY: at the restart of the memory (the end of the vectors' life in the frame), before the game writes the V#,
   * DMA_DATA packets (CP DMA through L2, CP_SYNC) go into the game's own list and copy the vectors (data + compression
   * metadata, same distance) to our area; XRS reads the copy. cp_want: 1 = the hook allocates the area; 2 = copy; 3 = stopped (odd cursor) */
  uint64_t cp_va, cp_size, cp_src, cp_dst, cp_len, cp_msrc, cp_mdst, cp_mlen;
  uint64_t cp_n, cp_skip, cp_frame, cp_badcur;
  int64_t cp_phys; int32_t cp_rc, cp_want;
  uint64_t cp_size2, cp_align; int32_t cp_rc2, cp_async;   /* (53b) 2nd try: exact size, 64 KiB alignment; (RC3) cp_async (was cp_pad): 1 = DMA_DATA without CP_SYNC */
  uint64_t cp_mark;   /* (53d) GPU address where a WRITE_DATA after the copies writes the frame: proves that the GPU executed it */
  /* (53e) the restart is the START of the vectors' life (53d: the GPU copies, but before the game writes). The copy goes K calls later,
   * IN THE SAME LIST (same cb object): the passes that write/read the vectors come later in it. The injector scans K. */
  uint64_t hit_cb; uint32_t after, after_last, cp_k, cp_kdone;
  /* (53f) RECORDING of the list with the restart: 1 frame (from one restart to the next) of calls {reg, n, value 0, position} in stg + rec_buf_off.
   * rec_on: 1 = requested (starts at the next restart), 2 = recording, 3 = ready. The injector does not upload while it records. */
  uint32_t rec_on, rec_n, rec_max, rec_pad; uint64_t rec_buf;
  /* (53g) FIXED MARKER: the passes that use the vectors have their descriptor (T#) in a table at the end of the list block (embedded
   * data); the engine passes the table pointer in the registers. Every call with a pointer into the readable range
   * is looked at (64 words); the vectors' T# found = reference. The copy goes into the next call of the same list after
   * reference number ref_r of the frame (counted from the restart). ref_r = 0: copy off. */
  uint32_t ref_n, ref_last_n, ref_r, ref_done; uint64_t pend_cb, ref_scans;
  uint64_t ref_cb[16]; uint32_t ref_reg[16], ref_pos[16];
  /* (RC19) ref_probe = 1: the search counts every reference of the frame (up to 16) while the copy stays after reference ref_r:
   * the injector reads the real count while the copy sits on a lower reference (the search alone stops at ref_r) */
  uint32_t ref_probe, ref_probe_pad;
  /* (RC24, tune gancho 1) the fast hook (sub_new). q: everything a call reads, one cache line, written only by the injector, at the
   * reset (once per frame) and at each reference found (up to 16 per frame): never per call. r, lim, flt, lo and hi are latched at the
   * reset. n = references found in this frame; the search runs only while n < lim. pend: list waiting for the copy (0 = none). */
  _Alignas(64) struct { uint64_t pend, fn, lo, hi; uint32_t n, lim, r, flt, vb_lo, vb_hi, vec_w0, pad; } q;
  _Alignas(64) uint32_t flt_on, out_n, out_reg, qpad;   /* flt_on: only compute user-data registers may hold a reference; out_n: references seen outside them while the filter was off */
  /* (RC24) cost sample: for 0.5 s every 10 s the GOT points at sub_meas, which counts the calls of each thread in its own cache line and
   * times 1 of 64 (rdtsc): hook + game function in tot, game function alone (sub_org) in org, the clock itself in ovh */
  _Alignas(64) struct { uint64_t target, real; } m;
  _Alignas(64) struct sub_slot { uint64_t tid, calls, armed, t_org, n, tot, org, ovh; } slot[32];
};
/* (RC24) rhythm: the anti-lag decided per frame on the flip thread, and what each stage of the game takes. At stg + MH_RIT_DATA.
 * The anti-lag sleeps on the game's logic thread before its first pad read of the frame. When the logic needs nearly the whole frame the
 * sleep itself makes the frame longer than two vsyncs; so in automatic mode it goes to 0 at the first signs of that (frames longer
 * than 33.7 ms adding up, or the limiter's wait almost gone) and comes back 1 ms at a time after a calm period that doubles on every failure. */
#define MH_RIT_DATA 0xF9300ULL
struct rit_fr { uint32_t dt, wait, al, lper, lcpu, fcpu, over, pend; };   /* us: frame to frame, limiter wait asked, anti-lag slept, logic period, CPU time of the logic and flip threads, limiter wait beyond what was asked */
struct rit {
  uint64_t magic, fn_clock;             /* clock_gettime of the game (thread CPU time); 0 = not measured */
  uint32_t t_ms, al_max; int32_t aut; uint32_t i;   /* rdtsc per ms; injector: limit in us and automatic on; i: frames written to fr */
  uint32_t al, acc, low, good, need, hold, full, since, cuts, ups;   /* automatic: us in use and its counters (frames) */
  uint64_t p_tid, p_tsc, p_cpu, f_cpu; uint32_t p_slept, lper, lcpu, nfast;
  uint64_t fl_full, fl_fast;   /* floor (rdtsc) when automatic: fast while the queue is at or under the limiter's target, full otherwise; fl_fast 0 = the injector's value stays. nfast: frames on the fast one */
  struct rit_fr fr[64];
};
#define RIT_MAGIC 0x3152544952ULL
#define SUB_MAGIC 0x3142555344435053ULL   /* "SPCDSUB1" */
