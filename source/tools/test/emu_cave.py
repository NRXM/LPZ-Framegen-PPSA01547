# SPDX-License-Identifier: GPL-3.0-or-later
# runs the generated 3rd-buffer routine for both versions with fake imports
import os,struct,sys
from unicorn import *; from unicorn.x86_const import *
sys.path.insert(0,os.path.join(os.path.dirname(os.path.abspath(__file__)),'../../boot3')); sys.dont_write_bytecode=True
from mkcave3 import tables,routine
for v,t in sorted(tables().items()):
  for fmt,aux,st0 in((28,0,0),(24,0,0),(28,1,0),(28,0,4)):   # st0 4 = memory functions not known yet: only the game's own call
    B=0x400000; code=routine(t); u=Uc(UC_ARCH_X86,UC_MODE_64); pages=set()
    def mp(a):
        a&=~0xfff
        if a not in pages: u.mem_map(a,0x1000); pages.add(a)
    AT=0x9000000; mp(AT); u.mem_write(AT,code); names={B+t['GB_STUB_'+k]:k for k in('REG2','ALLOC','MAP','DMSIZE')}
    for a in names: mp(a); u.mem_write(a,b'\xc3')
    ST=B+t['GB_CAVE_STATE']; TAB=B+t['GB_DISP_BUF0']
    for a in(ST,TAB,TAB+0x200,B+t['GB_DISP_FMT'],B+t['GB_DISP_AUX']): mp(a)
    u.mem_write(B+t['GB_DISP_FMT'],bytes([fmt])); u.mem_write(B+t['GB_DISP_AUX'],bytes([aux])); u.mem_write(ST+0x24,b'\1'); u.mem_write(ST,bytes([st0]))
    u.mem_write(TAB,struct.pack('<Q24xQ24x',0x1111,0x2222)); 
    if aux: u.mem_write(TAB+64,struct.pack('<Q',0x3333))
    S=0x70000000; [mp(S+k*0x1000) for k in(-1,0)]; calls=[]
    def h(uc,a,s,_):
        if a in names:
            n=names[a]; r=lambda x:uc.reg_read(x); calls.append(n); ret=0
            if n=='DMSIZE': ret=0x300000000
            if n=='ALLOC': calls.append((hex(r(UC_X86_REG_RDX)),'type',r(UC_X86_REG_R8))); uc.mem_write(r(UC_X86_REG_R9),struct.pack('<Q',0x5000000))
            if n=='MAP': uc.mem_write(r(UC_X86_REG_RDI),struct.pack('<Q',0x2000000000))
            if n=='REG2': calls.append(('count',r(UC_X86_REG_R8),[hex(struct.unpack('<Q',uc.mem_read(TAB+32*i,8))[0]) for i in range(5)]))
            uc.reg_write(UC_X86_REG_RAX,ret)
    u.hook_add(UC_HOOK_CODE,h); u.mem_write(S,struct.pack('<Q',0x9000800)); u.reg_write(UC_X86_REG_RSP,S)
    for r,x in((UC_X86_REG_RCX,TAB),(UC_X86_REG_R8,2)): u.reg_write(r,x)
    u.emu_start(AT,0x9000800,count=5000)
    if st0: assert calls==['REG2',('count',2,['0x1111','0x2222','0x0','0x0','0x0'])] and u.mem_read(ST,1)[0]==4, calls
    print(v,'fmt',fmt,'aux',aux,calls,'state',u.mem_read(ST,1)[0],'table after',[hex(struct.unpack('<Q',u.mem_read(TAB+32*i,8))[0]) for i in range(4)])
