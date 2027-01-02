"""Rewrite the translated ARM9 banks as straight-line C.

The generated banks account for every instruction on its own: program counter,
cycle, yield and interrupt checks, and one host function for each run of about
seven instructions. This pass joins the runs that belong to one guest function,
adds up their cycles and checks for interrupts where a loop or call begins. Main
memory and DTCM are reached directly. Everything else still goes through the
bus, with the clock brought up to date first, so devices see the same time.

The original functions stay in place for entries in the middle of a run and for
the few instructions that are not handled here. Cycle counts match them.

usage: fastbank.py ROM BANKS ARM9_IMAGE OUTPUT
"""
import collections, glob, os, re, struct, sys

ROM, BANKS, IMAGE, OUT = sys.argv[1:5]

def blz(d):
    d=bytes(d); inc=struct.unpack('<I',d[-4:])[0]
    if not inc: return d[:-4]
    hl=d[-5]; enc=struct.unpack('<I',d[-8:-4])[0]&0xFFFFFF
    dec=len(d)-enc; raw=d[:dec]; src=d[dec:len(d)-hl][::-1]; n=enc+inc
    out=bytearray(); p=0
    while len(out)<n:
        f=src[p]; p+=1
        for b in range(7,-1,-1):
            if f>>b&1:
                w=src[p]<<8|src[p+1]; p+=2
                L=(w>>12)+3; D=(w&0xFFF)+3
                for _ in range(L): out.append(out[-D])
            else: out.append(src[p]); p+=1
            if len(out)>=n: break
    return raw+bytes(out[:n][::-1])
def overlays(path):
    d=open(path,'rb').read(); fat,=struct.unpack_from('<I',d,0x48); o,s=struct.unpack_from('<II',d,0x50); r={}
    for i in range(o,o+s,32):
        oid,addr,size,bss,a,b,fid,fl=struct.unpack_from('<8I',d,i); st,en=struct.unpack_from('<II',d,fat+8*fid)
        x=d[st:en]
        if fl>>24&1: x=blz(x[:fl&0xFFFFFF] if fl&0xFFFFFF else x)
        assert len(x)==size,(oid,len(x),size); r[oid]=(addr,x)
    return r

def load_bank(b):
    fns={}
    for f in sorted(glob.glob(BANKS+'/'+b+'_[0-9][0-9].c')):
        t=open(f).read()
        for m in re.finditer(r'^void (\w+)\(void\) \{\n(.*?)^\}\n',t,re.S|re.M):
            fns[m[1]]=m[2]
    d=open(BANKS+'/'+b+'_dispatch.c').read()
    by={m[1]:bytes(int(x,16) for x in re.findall(r'0x(\w\w)u',m[2])) for m in re.finditer(r'static const uint8_t (\w+)\[\] = \{(.*?)\};',d,re.S)}
    val={m[1]:(int(m[2],16),by[m[4]]) for m in re.finditer(r'static const NdsStaticValidation (\w+) = \{0x(\w+)u, (\d+)u, (\w+), ',d)}
    ent=[(int(a,16),int(t),f,v) for a,t,f,v in re.findall(r'\{0x([0-9A-F]+)u, (\d)u, (\w+), &?(\w+)\}',d)]
    return fns,val,ent

OV=overlays(ROM)
A9=open(IMAGE,'rb').read()
B={b:load_bank(b) for b in open(BANKS+'/registration-order.txt').read().split() if 'arm9' in b}
HARD=re.compile(r'runtime_(read_user_reg|write_user_reg|msr_spsr|mrs_spsr|exception_return|unimplemented_op|restore_cpsr|coproc_cdp|coproc_read)|arm_shift_')
NM=re.compile(r'sonic_\w+?_(afunc|tfunc|sptra|sptrt)_([0-9A-F]{8})')
def key(name):
    m=NM.fullmatch(name); return (int(m[2],16), 1 if m[1] in('tfunc','sptrt') else 0)
class Node: pass
def parse(name,text):
    n=Node(); n.name=name; n.key=key(name); n.insn=[]
    parts=re.split(r'^L_([0-9A-F]{8}):\n',text,flags=re.M)
    for i in range(1,len(parts),2): n.insn.append((int(parts[i],16),parts[i+1]))
    n.hard=bool(HARD.search(text)); n.hook=bool(re.search(r'\b(rush_|nds_sonic_)\w+\(',text))
    return n
groups=collections.defaultdict(dict)
skipped=collections.Counter()
for bank,(fns,val,ent) in B.items():
    v_of={f:v for a,t,f,v in ent}
    for name,text in fns.items():
        v=v_of.get(name)
        if v is None: skipped['noentry']+=1; continue
        k=key(name); a=k[0]
        if v=='0': g='m'
        else:
            va,vb=val[v]; c=[x for x in (0,1) if OV[x][0]<=va and OV[x][1][va-OV[x][0]:va-OV[x][0]+len(vb)]==vb]
            inm=0x02000000<=va and A9[va-0x02000000:va-0x02000000+len(vb)]==vb
            if inm and not c: g='m'
            elif len(c)==1 and not inm: g=c[0]
            else: skipped['ambiguous']+=1; continue
        if not (0x01FF8000<=a<0x02000000 or 0x02000000<=a<0x023C0000): skipped['range']+=1; continue
        n=parse(name,text); n.bank=bank
        old=groups[g].get(k)
        if old and not(n.hook and not old.hook): skipped['dup']+=1; continue
        groups[g][k]=n
for g in groups:
    h=[k for k,n in groups[g].items() if n.hard]
    for k in h: del groups[g][k]
    pass
SLOT=r'\{ static NdsLinkSlot (\w+) = \{0, 0u, 0x([0-9A-F]+)u, 0\};\s*'
def node_at(g,k):
    if k in groups[g]: return (g,k)
    if g!='m' and k in groups['m']: return ('m',k)
    return None
HOOKED={(0x023425D0,0)}
def split_target(x): x=int(x,16); return (x&~1,x&1)
# first pass: normalise transfers into markers
def normalise(n):
    out=[]; prevhi=None
    for pc,t in n.insn:
        t=re.sub(r'if \(runtime_inline_leaf_admit\([^)]*\)\) \{','if (0) {',t)
        t=re.sub(SLOT+r'runtime_link_(?:fallthrough|branch)\(&\1\); \}\s*return;',lambda m:'@TAIL %s@'%m[2],t)
        t=re.sub(SLOT+r'if \(0\) \{',r'{ if (0) {',t)
        t=re.sub(SLOT+r'runtime_link_call\(&\1\); \}',lambda m:'@CALL %s@'%m[2],t)
        t=re.sub(r'runtime_link_call\(&_lnk_(\w{8})_c\);',lambda m:'@CALLX@',t)
        def nm(m): k=key(m[1]); return '@%s %X@'%('TAIL' if m[3] else 'CALL',k[0]|k[1])
        t=re.sub(r'(?<![\w=] )\b(sonic_\w+?_(?:afunc|tfunc|sptra|sptrt)_([0-9A-F]{8}))\(\);(\s*return;)?',nm,t)
        m=re.search(r'_blt_\w+ = \(g_cpu\.R\[14\] \+ 0x(\w+)u\) & ~(\d)u;',t)
        if m and prevhi is not None:
            x=(prevhi+int(m[1],16))&0xFFFFFFFF; x=(x&~3) if m[2]=='3' else (x|1)
            t,c=re.subn(r'runtime_dispatch(?:_with_exchange)?\(_blt_\w+\);','@CALL %X@'%x,t); assert c==1,t
        m=re.search(r'g_cpu\.R\[14\] = 0x(\w+)u;',t); prevhi=int(m[1],16) if m and '@' not in t and 'push_return' not in t else None
        out.append((pc,t))
    n.insn=out
callx=0
for g in groups:
    for n in groups[g].values(): normalise(n)
# unresolved inline admit sites: take the BL target from the R15 store
for g in groups:
    for n in groups[g].values():
        for i,(pc,t) in enumerate(n.insn):
            if '@CALLX@' in t:
                x=re.search(r'g_cpu\.R\[14\] = 0x\w+u;\s*g_cpu\.R\[15\] = 0x(\w+)u;',t)[1]
                # drop the inline copy completely: body between "{ if (0) {" and "} else {"
                a=t.index('{ if (0) {'); b=t.index('} else {',a); t=t[:a]+'{ {'+t[b+8:]
                n.insn[i]=(pc,t.replace('@CALLX@','@CALL %s@'%x)); callx+=1
# edges
for g in groups:
    for n in groups[g].values():
        n.g=g; txt='\n'.join(t for _,t in n.insn)
        n.tail=[node_at(g,split_target(x)) for x in re.findall(r'@TAIL (\w+)@',txt) if split_target(x) not in HOOKED]
        n.call=[node_at(g,split_target(x)) for x in re.findall(r'@CALL (\w+)@',txt)]
        n.tail=[x for x in n.tail if x]; n.call=[x for x in n.call if x]
ALL={(g,k):n for g in groups for k,n in groups[g].items()}
roots=set()
for n in ALL.values():
    roots|=set(n.call)
    roots|={x for x in n.tail if x[0]!=n.g}
pred=collections.defaultdict(set)
for i,n in ALL.items():
    for x in n.tail: pred[x].add(i)
roots|={i for i in ALL if not pred[i]}
# propagate; a node reached from two roots becomes a root itself
while True:
    owner={r:r for r in roots}; new=set(); work=list(roots)
    while work:
        i=work.pop(); r=owner[i]
        for x in ALL[i].tail:
            if x in roots: continue
            if x not in owner: owner[x]=r; work.append(x)
            elif owner[x]!=r: new.add(x)
    left=[i for i in ALL if i not in owner]
    if left and not new: new={min(left)}
    if not new: break
    roots|=new
members=collections.defaultdict(list)
for i,r in owner.items(): members[r].append(i)
# ---- flag liveness (bits N1 Z2 C4 V8)
CU={0:2,1:2,2:4,3:4,4:1,5:1,6:8,7:8,8:6,9:6,10:9,11:9,12:11,13:11,14:0,15:0}
def insn_flags(t):
    """(gen, kill)"""
    use=kill=0
    tt=re.sub(r'_co_\w+ = cpsr_c\(\);|arm_set_nzc_logic\(\w+, cpsr_c\(\)\)','',t)
    if 'cpsr_c()' in tt or re.search(r'cpsr_c\(\)',tt): use|=4
    for m in re.finditer(r'arm_cond_passes_i\(0x(\w)u\)',t): use|=CU[int(m[1],16)]
    un=re.findall(r'^    (arm_set_\w+)\(',t,re.M)
    for s in un: kill|={'arm_set_nz':3,'arm_set_nzc_logic':3}.get(s,15)
    return use,kill
for n in ALL.values():
    use=0;kill=0
    for pc,t in n.insn:
        u,k=insn_flags(t); use|=u&~kill; kill|=k
    n.use,n.kill=use,kill; n.live=use
# intra-leader loops only add uses already counted or killed; treat conservatively
chg=True
while chg:
    chg=False
    for n in ALL.values():
        o=0
        for x in n.tail+n.call: o|=ALL[x].live
        l=n.use|(o&~n.kill)
        if l!=n.live: n.live=l; chg=True
def fname(r): return f'rush_fast_{r[0]}_{r[1][0]:08X}'+('t' if r[1][1] else '')
def split(x): x=int(x,16); return (x&~1,x&1)
def at(g,k):
    if (g,k) in ALL: return (g,k)
    if ('m',k) in ALL: return ('m',k)
def numc(pc,thumb):
    if pc<0x02000000: return 0 if thumb and pc&2 else 1
    if thumb and pc&2: return 0
    return 1 if (pc+(4 if thumb else 8))&0x1F else 3
DROP=re.compile(r'^\s*(if \(runtime_should_yield\(\)\) return;|\+\+g_insn_count.*|if \(g_insn_hook_armed\).*|runtime_trace_event\(.*\);|runtime_live_transfer\(.*\);|/\*.*\*/)\s*$')
PROT=set()
def multi(x,t):
    """Combine the bounds check of a block load or store."""
    a=f'_a_{x}'; first=t.find(f'{{ uint32_t _m = runtime_mem_cycles({a} & ~3u'); step=f'{a} += 4u;'
    if t.count(step)<2 or first<0: return t
    end=t.rindex(step)+len(step); blk=t[first:end]
    n=blk.count(step)
    if len(re.findall(r'bus_\w+\(',blk))!=n or 'runtime_read' in blk: return t
    decl=''.join(f'uint32_t {v};\n' for v in re.findall(r'uint32_t (_pc_\w+) =',blk)); blk=re.sub(r'uint32_t (_pc_\w+) =',r'\1 =',blk)
    wr='bus_write' in blk; k=0; fast=[]
    for l in blk.split('\n'):
        if 'runtime_mem_cycles' in l: continue
        if step in l: k+=1; continue
        l=l.replace(f'bus_read_u32({a} & ~3u)',f'p_[{k}].w')
        l=re.sub(r'bus_write_u32\(%s & ~3u, (.*)\);'%a,lambda m:f'p_[{k}].w = {m[1]};',l)
        fast.append(l)
    tm=f'TOUCH(g_busf_main, MAIN_OFF(s_)); TOUCH(g_busf_main, MAIN_OFF(s_) + {4*n-4}u);' if wr else ''
    td=tm.replace('main','dtcm').replace('MAIN','DTCM')
    return (t[:first]+decl+f'''{{ const uint32_t s_ = {a} & ~3u; RushCell* p_ = 0; uint32_t c_ = 1u;
    if (LIKELY(MAIN_OFF(s_) < MAIN_SPAN - 64u)) {{ p_ = MAINP(MAIN_OFF(s_)); c_ = 3u; {tm} }}
    else if (LIKELY(DTCM_OFF(s_) < DTCM_SPAN - 64u)) {{ p_ = DTCMP(DTCM_OFF(s_)); {td} }}
    if (LIKELY(p_)) {{
'''+'\n'.join(fast)+f'\n_data_{x} += c_ + {n-1}u; {a} += {4*n}u;\n}} else {{\n'+blk+'\n} }'+t[end:])
LDRL=re.compile(r'\{ uint32_t _w = bus_read_u32\((_ea_\w+) & ~3u\); uint32_t _rot = .*; (_v_\w+) = \(_rot == 0u\).*\}')
LDHL=re.compile(r'\{ uint32_t _h = bus_read_u16\((_ea_\w+) & ~1u\); if .*else (_v_\w+) = _h; \}')
LSHL=re.compile(r'if \((_ea_\w+) & 1u\) (_v_\w+) = \(uint32_t\)\(int32_t\)\(int8_t\)bus_read_u8\(\w+\);\s*else \w+ = \(uint32_t\)\(int32_t\)\(int16_t\)bus_read_u16\(\w+\);')
STRL=re.compile(r'bus_write_u32\((_ea_\w+) & ~3u, (.*)\);')
STHL=re.compile(r'bus_write_u16\((_ea_\w+) & ~1u, \(uint16_t\)\((.*)\)\);')
def single(x,t):
    mc=re.findall(r'\{ uint32_t _m = runtime_mem_cycles\(_ea_\w+, \du, 0u\); [^\n]*\n',t)
    if len(mc)!=1 or t.count('runtime_mem_cycles')!=1: return t
    d='_data_'+x
    for p,f in ((LDRL,lambda m:f'LDR({m[2]}, {m[1]}, {d});'),(LDHL,lambda m:f'LDRH({m[2]}, {m[1]}, {d});'),(LSHL,lambda m:f'LDRSH({m[2]}, {m[1]}, {d});'),
                (STRL,lambda m:f'STR({m[1]}, {m[2]}, {d});'),(STHL,lambda m:f'STRH({m[1]}, {m[2]}, {d});')):
        u,c=p.subn(f,t)
        if c==1: STAT[f.__code__.co_consts]=STAT.get(f.__code__.co_consts,0)+1; return u.replace(mc[0],'')
    return t
STAT={}
def insn(root,node,pc,t,thumb):
    g=root[0]; x=f'{pc:08X}'
    t='\n'.join(l for l in t.split('\n') if not DROP.match(l))
    t=re.sub(r'nds_code_numc\(0x(\w+)u, NDS_ARM9_CODE_K\(0x\w+u, (\d)\)\)',lambda m:f'{numc(int(m[1],16),int(m[2]))}u',t)
    t=t.replace(f'g_cpu.R[15] = 0x{x}u;\n','',1)
    mem=bool(re.search(r'bus_(read|write)|runtime_(coproc_write|msr_cpsr)|g_cpu\.cpsr = ',t))
    special=bool(re.search(r'runtime_(coproc|msr|swi)',t)) or bool(re.search(r'g_cpu\.cpsr(?! \|=| &=)',t))
    t=multi(x,t); t=single(x,t)
    nx=re.findall(r'^    g_cpu\.R\[15\] = 0x(\w+)u;\n    runtime_tick\(',t,re.M)
    if 'runtime_swi' not in t: t=re.sub(r'^\s*g_cpu\.R\[15\] = 0x\w+u;\n','',t,flags=re.M)
    t=re.sub(r'\bruntime_trace_event\(.*?\);','',t)
    out=[]; lastcall=False
    for l in t.split('\n'):
        s=l.strip()
        if not s: continue
        if s=='if (runtime_unwinding()) return;':
            if lastcall: out.append('if (g_nds_unwinding) return;')
            lastcall=False; continue
        lastcall=False
        s=s.replace('runtime_tick(','TICK(')
        m=re.match(r'if \(runtime_slice_yield\(\)\) \{ g_cpu\.R\[15\] = 0x(\w+)u; return; \}',s)
        if m: out.append(f'HEADAT(0x{m[1]}u);'); continue
        m=re.search(r'@TAIL (\w+)@',s)
        if m:
            k=split(m[1]); T=at(g,k) if k not in HOOKED else None
            if T and owner[T]==root and T not in roots or T==root:
                out.append((f'HEADAT(0x{k[0]:08X}u); ' if k[0]<=pc else '')+f'goto N_{k[0]:08X}{"t" if k[1] else ""};')
            elif T and T in roots:
                PROT.add(T); out.append(f'g_cpu.R[15] = 0x{k[0]:08X}u; FLUSH(); {"COMMIT(); " if ALL[T].live else ""}{fname(T)}(); return;')
            else:
                i=f'{k[0]:08X}'; out.append(f'g_cpu.R[15] = 0x{i}u; FLUSH(); COMMIT(); {{ static NdsLinkSlot s_ = {{0, 0u, 0x{k[0]|k[1]:08X}u, 0}}; runtime_link_branch(&s_); }} return;')
            continue
        m=re.search(r'@CALL (\w+)@',s)
        if m:
            k=split(m[1]); T=at(g,k) if k not in HOOKED else None; pre=f'g_cpu.R[15] = 0x{k[0]:08X}u; FLUSH(); '
            if T: PROT.add(T); assert T in roots; c=pre+("COMMIT(); " if ALL[T].live else "")+fname(T)+'();'
            else: c=pre+f'COMMIT(); {{ static NdsLinkSlot s_ = {{0, 0u, 0x{k[0]|k[1]:08X}u, 0}}; runtime_link_call(&s_); }}'
            out.append(s.replace(m[0],c)); lastcall=True; continue
        m=re.match(r'runtime_call_push_return\((0x\w+)u\);',s)
        if m: out.append(f'rush_push(({m[1]}u & ~1u) | {thumb}u);'); continue
        if 'runtime_call_should_return' in s:
            out.append('FLUSH();'); out.append(s.replace('runtime_call_should_return','rush_ret')); continue
        if re.match(r'runtime_dispatch',s): out.append('FLUSH(); COMMIT();'); out.append(s); lastcall=True; continue
        if re.match(r'runtime_swi',s): out.append('FLUSH();'); out.append(s); continue
        if re.match(r'runtime_coproc|runtime_msr',s): out.append(f'slow = 1u; FLUSH(); g_cpu.R[15] = PC_; '+s); continue
        if re.match(r'g_cpu\.cpsr = ',s): out.append(s+' slow = 1u;'); continue
        assert 'runtime_' not in re.sub(r'runtime_(mem_cycles|mul_cycles|call_cancel_return|clz|tick)','',s), s
        out.append(s)
    if special: out.insert(0,'COMMIT();')
    if nx and (mem or special):
        # the last TICK is the fall-through one
        i=max(j for j,l in enumerate(out) if l.startswith('TICK('))
        out.insert(i+1,('LOADF(); ' if special else '')+f'POLL(0x{nx[-1]}u);')
    return f'L_{x}: {{ const uint32_t PC_ = 0x{x}u; (void)PC_;\n'+'\n'.join(out)+'\n}\n'
def function(root):
    ms=sorted(members[root],key=lambda i:i[1]); o=[f'void {fname(root)}(void) {{\nLOCALS; LOADF();\nHEADAT(g_cpu.R[15]);\nif (UNLIKELY(g_cpu.R[15] != 0x{root[1][0]:08X}u)) switch (g_cpu.R[15]) {{\n']
    for i in ms:
        if i!=root: o.append(f'case 0x{i[1][0]:08X}u: goto N_{i[1][0]:08X}{"t" if i[1][1] else ""};\n')
    o.append(f'default: break; }}\ngoto N_{root[1][0]:08X}{"t" if root[1][1] else ""};\n')
    for i in ms:
        n=ALL[i]; o.append(f'N_{i[1][0]:08X}{"t" if i[1][1] else ""}:;\n')
        pre=f'n{i[1][0]:08X}_'
        for pc,t in n.insn:
            b=insn(root,n,pc,t,i[1][1])
            # labels are per leader; leaders may overlap
            b=re.sub(r'\bL_([0-9A-F]{8})\b',lambda m:'L'+pre+m[1],b)
            o.append(b)
        if not re.search(r'(return;|goto \w+;)\s*\}\s*$',o[-1]): o.append('return;\n')
    o.append('}\n\n'); return ''.join(o)
os.makedirs(OUT,exist_ok=True)
for f in glob.glob(OUT+'/rush_fast_*'): os.remove(f)
rs=sorted(roots,key=lambda r:(str(r[0]),r[1])); N=40; tot=sum(len(ALL[i].insn) for i in ALL); cur=[];cnt=0;files=0
ext='''#include "rush_fast.h"
extern uint32_t nds_sonic_piston_cull_extent(unsigned, uint32_t, uint32_t);
extern uint16_t nds_sonic_world_sprite_scale(unsigned, uint16_t, uint32_t);
'''
sm=set()
for g in glob.glob(BANKS+'/sonic_arm9_*_[0-9][0-9].c'):
    for l in open(g):
        if l.startswith('extern ') : sm.add(l.strip())
        if l.startswith('/* 0x'): break
ext='#include "rush_fast.h"\n'+'\n'.join(sorted(sm))+'\n'
def dump():
    global cur,cnt,files,PROT
    open(f'{OUT}/rush_fast_arm9_{files:02d}.c','w').write(ext+''.join(f'void {fname(p)}(void);\n' for p in sorted(PROT,key=str))+'\n'+''.join(cur)); cur=[];cnt=0;files+=1;PROT=set()
for r in rs:
    cur.append(function(r)); cnt+=sum(len(ALL[i].insn) for i in members[r])
    if cnt>tot/N: dump()
if cur: dump()
with open(f'{OUT}/rush_fast_arm9_table.c','w') as f:
    f.write('#include <stdint.h>\n'+''.join(f'void {fname(r)}(void);\n' for r in rs))
    f.write('const struct { uint32_t pc; uint32_t overlay; uint32_t word; void (*fn)(void); } g_rush_fast[] = {\n')
    rows=[]
    for i,r in owner.items():
        pc,th=i[1]; w=0
        if i[0]!='m': b,x=OV[i[0]]; w=struct.unpack_from('<I',x,(pc&~3)-b)[0]
        rows.append((pc|th,{'m':0,0:1,1:2}[i[0]],w,fname(r)))
    rows.sort(); f.write(''.join('{0x%08Xu, %du, 0x%08Xu, %s},\n'%x for x in rows)); f.write('};\nconst unsigned g_rush_fast_len = %du;\n'%len(rows))
print('files',files,'rows',len(rows),'same pc both overlays',len(rows)-len({x[0] for x in rows}))
