/* Copyright (C) 2026 LPZ - SPDX-License-Identifier: GPL-3.0-or-later */
/* (TEST93-TAA) MEASUREMENT OF THE GAME'S UPSCALER - data shared between the routine inside the game (taa.c) and the injector (taa_hook.h).
 *
 * Credit (GPL): the FACTS below about the upscaler of game 01.002.001 come from ViceFX / ps5-mvfg (Sword), files
 * native/m3b3/mvview.inc and native/m3b3/fsr4/fsr4_f2.inc: the pointer to the active upscaler, the vtable, slot 13 = "apply" and its
 * original address; the 6 arguments (a = 7 returned images, b = the upscaler, c = inputs); the inputs c+0x00 render
 * color, c+0x08 depth, c+0x28 vectors, c+0x3d camera cut, c+0x48 field of view; in the upscaler b+0x58..+0x88 as the 7
 * images (apply rotates them), b+0xf8/+0xfc the jitter after apply, b+0x1c8 counter mod b+0x1c0; the 32-byte descriptor of an
 * image at obj -> +8 -> +0x28 -> +0x18. No code was copied: only addresses and offsets. */
#pragma once
#include <stdint.h>
#define TAA_ACTIVE   (0x400000ULL + GB_TAA_ACTIVE)             /* pointer to the active upscaler */
#define TAA_VT       (0x400000ULL + GB_TAA_VT)             /* vtable of the upscaler (the one build 01.002.001 uses) */
#define TAA_VT_SLOT  (TAA_VT + 13ULL * 8ULL)                  /* posicao 13 = apply */
#define TAA_ORIG     (0x400000ULL + GB_TAA_APPLY)             /* o apply original */
#define MH_TAA_DATA  0xFA000ULL                               /* stg + 0xFA000: struct taa_area (after the data of sub.h) */
#define TAA_MAGIC    0x3141415441545A4CULL                    /* "LZTATAA1" */
#define TAA_NCAP 16                                           /* frames in a row per capture */
#define TAA_NREC (TAA_NCAP + 4)                               /* 0..15 = capture; 16..19 = ring of the learning phase */
#define TAA_NLUT 16
#define TAA_LIST_SLOT 0x400u                                  /* bytes per capture list (2 per frame: screen buffer 0 / 1) */
struct taa_rec {
  uint64_t seq;            /* number of the call, written last (0 = record being written) */
  uint64_t tsc, a, b, c;   /* clock (rdtsc) and the first 3 arguments */
  uint64_t in[22];         /* c[0..21] BEFORE apply (c+0x00..+0xaf) */
  uint64_t pre[7], res[7]; /* b+0x58..+0x88 before apply; a[0..6] after (the 7 returned images) */
  uint32_t bf[48];         /* b+0x40..+0xff AFTER apply (jitter = bf[46], bf[47]) */
  uint32_t bt[16];         /* b+0x190..+0x1cf AFTER apply (bt[12] = modulus +0x1c0, bt[14] = counter +0x1c8) */
  uint32_t armed, miss;    /* armed = k + 1 once the GPU list of this frame was requested; miss: bit i = object i not in the table */
  uint32_t pad[2];
};
struct taa_lut { uint64_t obj; uint32_t d[8]; };   /* image object of the game -> 32-byte descriptor (resolved from OUTSIDE by the injector) */
struct taa_area {
  uint64_t magic;
  uint32_t on, mode;       /* on 0 = only passes on; mode 1 = learn (ring 16..19), 2 = capture (records 0..cap_n-1), 3 = finished */
  uint64_t calls;
  uint32_t cap_n, cap_k;
  uint32_t gpu, nlut;      /* gpu 1 = write the frame's table and request the list (s->taa_arm) */
  uint64_t tables;         /* table of frame 0 (memory of the pipe); frame k at tables + k * tbl_sz */
  uint32_t tbl_sz, tbl_off[4];   /* bytes: where the T# of color, depth, vectors and TAA output go inside the table */
  uint32_t mem_done;
  uint64_t fn_dmsize, fn_avail_dm, fn_avail_flex;   /* free memory of the game process (measured once, at the 1st call) */
  uint64_t dm_pool, dm_free, dm_free_at, flex_free; int32_t rc_dm, rc_flex;
  struct taa_lut lut[TAA_NLUT];
  struct taa_rec rec[TAA_NREC];
};
_Static_assert(MH_TAA_DATA + sizeof(struct taa_area) <= 0x100000ULL, "taa area too big");
