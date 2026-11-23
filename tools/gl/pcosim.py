#!/usr/bin/env python3
# pcosim.py IR.txt pco_const_imms.c U V [SHARED=value ...]: interpret the "shader ir after passes" listing of
# PCO_DEBUG_PRINT=fs for one pixel (fitrp inputs U V, after NIR moved varying arithmetic into the VS); prints the
# f16 pairs written to po0.. . Ops: mbyp fadd fmul fmad (.sat) tst movc pck logical bbyp0*; no samples. (9.65)
TRACE=[]
# Interpret PCO IR (PCO_DEBUG_PRINT "after passes") for one pixel.
import re, struct, sys, numpy as np
f32=np.float32
def F(u): return struct.unpack('<f',struct.pack('<I',u&0xffffffff))[0]
def U(x): return struct.unpack('<I',struct.pack('<f',float(f32(x))))[0]
consts={}
for m in re.finditer(r'\{\s*(0x[0-9a-f]+),\s*(\d+),\s*(false|true),\s*(false|true)\s*\}', open(sys.argv[2]).read()):
    if m.group(3)=='false' and m.group(4)=='false': consts.setdefault(int(m.group(2)),int(m.group(1),16))
from fractions import Fraction
def exact(x):
    if x==0 or abs(x)>=1e5: return x
    fr=Fraction(x).limit_denominator(2000)
    return float(fr) if abs(float(fr)-x)<=5e-7*max(1,abs(x)) else x
def run(lines, inputs, shared):
    R={}
    out={}
    for ln in lines:
        m=re.match(r'\s*\d+: \{(.*)\}(.*)$',ln)
        if not m: continue
        body=m.group(1)
        rpt=1
        mr=re.match(r'\s*repeat (\d+) ,',body)
        if mr: rpt=int(mr.group(1)); body=body[mr.end():]
        # split mapping part / ops / dest part
        parts=re.split(r'\s(?=p\d[a-z_]*: )',' '+body)
        head=parts[0]; ops=parts[1:]
        dests={}
        if ops:
            last=ops[-1]
            k=last.rfind(';')
            tail=last[k+1:]; ops[-1]=last[:k]
            for d in re.finditer(r'(w\d) = (\S+)',tail): dests[d.group(1)]=d.group(2)
        mp={}
        for a in re.finditer(r'(s\d|is\d) = (\S+?)(?:,|$)',head.strip()+','):
            mp[a.group(1)]=a.group(2)
        def reg(name):
            mm=re.match(r'([a-z]+)(\d+)(?:\.\.(\d+))?$',name)
            cls,idx=mm.group(1),int(mm.group(2))
            if cls=='r': return R.get(idx,0)
            if cls=='sc': return consts[idx]
            if cls=='sh': return shared.get(idx,0)
            raise Exception('reg '+name)
        def wreg(name,val):
            mm=re.match(r'([a-z]+)(\d+)',name)
            if mm.group(1)=='r': R[int(mm.group(2))]=val&0xffffffff
            elif mm.group(1)=='po': out[int(mm.group(2))]=val&0xffffffff
            else: raise Exception('wreg '+name)
        if not ops:
            if 'fitrp' in body:
                mm=re.search(r's3 = r(\d+)\.\.(\d+)',body); b=int(mm.group(1))
                for i,v in enumerate(inputs): R[b+i]=U(v)
            continue
        ft={}
        LAST=['ft0']
        def val(tok):
            mods=tok.split('.'); base=mods[0]; mods=mods[1:]
            if base in ('ft0','ft1','ft2','ft3','ft4','ftt','fte'): v=ft[base]
            elif base in mp:
                t=mp[base]
                v=val(t) if not re.match(r'[a-z]+\d',t) or t.startswith(('s','is','ft')) and not t.startswith(('sc','sh')) else reg(t)
            elif re.match(r'[a-z]+\d+$',base): v=reg(base)
            else: raise Exception('val '+tok+' in '+ln)
            if 'abs' in mods: v&=0x7fffffff
            if 'neg' in mods: v^=0x80000000
            if 'flr' in mods: v=U(np.floor(f32(F(v))))
            return v
        for op in ops:
            op=op.strip().rstrip(';').strip()
            mm=re.match(r'(p\d[a-z_]*): (\S+) (.*)$',op)
            ph,name,args=mm.group(1),mm.group(2),[a.strip() for a in mm.group(3).split(',')]
            n0=name.split('.')[0]; flags=name.split('.')[1:]
            if n0=='bbyp0bm_imm32':
                imm=args[3]; ft[args[0]]=U(exact(float(imm.rstrip('f'))))
            elif n0=='mbyp': ft[args[0]]=val(args[1])
            elif n0 in ('fadd','fmul','fmad'):
                a=[f32(F(val(x))) for x in args[1:]]
                r={'fadd':lambda:a[0]+a[1],'fmul':lambda:a[0]*a[1],'fmad':lambda:f32(a[0]*a[1])+a[2]}[n0]()
                r=f32(r)
                if 'sat' in flags: r=f32(min(max(r,0),1))
                ft[args[0]]=U(r)
            elif n0=='pck':
                if 'zero' in flags: ft[args[0]]=0
                elif 'one' in flags: ft[args[0]]=0x3f800000
                else: ft[args[0]]=('pck',[val(mp['s2'] if False else 's2')])
            elif n0=='tst':
                a=val(args[2]); b=val(args[3]) if args[3]!='_' else 0
                if 'f32' in flags:
                    fa,fb=F(a),F(b)
                    c={'ge':fa>=fb,'g':fa>fb,'l':fa<fb,'ne':fa!=fb,'e':fa==fb,'le':fa<=fb}[flags[1]]
                else:
                    c={'z':a==0,'nz':a!=0}[flags[1]]
                ft['ftt']=1 if c else 0
            elif n0=='movc':
                ft[args[0]]=val(args[3]) if ft['ftt'] else val(args[4])
            elif n0=='bbyp0s1': ft[args[0]]=val(args[2])
            elif n0=='logical':
                a=val(args[2]); b=val(args[4])
                ft[args[0]]={'xnor':~(a^b),'and':a&b,'or':a|b,'xor':a^b}[flags[0]]&0xffffffff
            else: raise Exception('op '+name)
            LAST[0]=args[0] if args[0].startswith('ft') else LAST[0]
            if n0=='tst' or (ph=='p0' and 'is0' in mp and mp['is0']=='s1'):
                pass
            # fte: the first internal source passes through
            if 'is0' in mp and ph in ('p0','p1'):
                pass
            if ph=='p1' or ph=='p0':
                if 'is0' in mp:
                    t=mp['is0']; ft['fte']=val(t)
        if 'pck.f16f16' in body:
            mm=re.search(r's2 = r(\d+)\.\.',head); b=int(mm.group(1))
            lo=np.float16(F(R.get(b,0))).view(np.uint16); hi=np.float16(F(R.get(b+1,0))).view(np.uint16)
            ft['ft2']=int(lo)|int(hi)<<16; LAST[0]='ft2'
        isalu=any(re.match(r'p\d[a-z_]*: (?!mbyp)',o.strip()) for o in ops)
        for w,d in dests.items():
            src=mp.get('is4' if w=='w0' else 'is5')
            if w in ft:
                v=ft[w]
            elif src is None:
                v=ft[LAST[0]]
            else:
                v=val(src)
            wreg(d,v)
            if isalu: TRACE.append((m.group(0).split(':')[0].strip(),d,v))
    return R,out
if __name__=='__main__':
    lines=open(sys.argv[1]).read().split('shader ir after passes:')[1].splitlines()
    u,v=float(sys.argv[3]),float(sys.argv[4])
    sh={int(k):U(float(x)) for k,x in (a.split('=') for a in sys.argv[5:])}
    R,out=run(lines,[u,v],sh)
    for k,x in sorted(out.items()):
        lo=np.uint16(x&0xffff).view(np.float16); hi=np.uint16(x>>16).view(np.float16)
        print('po%d'%k, float(lo), float(hi))
