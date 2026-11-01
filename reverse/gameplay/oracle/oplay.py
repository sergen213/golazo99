from comp import *
import sys, struct
def nums(s): return [int(x,0) for x in s.split(',') if x] if s else []
def fnv(b):
    h=1469598103934665603
    for c in b: h=((h^c)*1099511628211)&0xffffffffffffffff
    return h
c=Comp()
pending=[]
def st52e3dc(e):
    # 0x52E3DC runs inside 0x4A9E10; with an empty sim result it only applies zero-event updates. Nothing
    # after it in 0x4A9E10 reads table 8, so the updates are applied after 0x4A9E10 returns (top level).
    if not (e.r8(OBJ+0x11458) or e.r8(OBJ+0x11444) in (0,1,2)): pending.append(1)
    return 0
def apply52e3dc():
    if not pending: return
    pending.clear()
    st=OBJ+4; rec=st+0x68d4+c.r16(st+0x11c)*0x14
    buf=c.alloc(0x200)
    for team in (c.r16(rec), c.r16(rec+2)):
        c.call(0x4abd90, eax=buf, edx=team)
        for i in range(c.r8(buf+0x8a)):
            c.call(0x4ca6a8, eax=OBJ, edx=c.r16(buf+0x8c+2*i), ebx=team, ecx=0, args=(0,0,0))
c.stubs[0x52e3dc]=st52e3dc
out=sys.argv[1]; t=int(sys.argv[2]); teams=nums(sys.argv[3])
extra={}
if len(sys.argv)>4: e=nums(sys.argv[4]); extra={e[i]:e[i+1] for i in range(0,len(e),2)}
if len(sys.argv)>5: extra[0x5c]=b''.join(struct.pack('<H',x) for x in nums(sys.argv[5]))
c.create(t, teams, extra=extra)
c.wr(0x633023, bytes(0x39))
log=open(out+'.log','w')
def dig(k): log.write('%s %016x %016x\n'%(k,fnv(c.obj()),fnv(c.rd(0x63305c,0x27274)))); log.flush()
c.call(0x4aaa00, eax=OBJ); dig(1)
n=0
while c.r32(OBJ+0x163cc)==0 and n<500:
    if c.r32(OBJ+0x114ec):
        c.w32(OBJ+0x114ec,0); c.call(0x4aaa00, eax=OBJ)
    else:
        # pre-match: 0x4A9DA4(obj, 0, options, 0x39, 0) + 0x52D530 competition part
        c.call(0x4a9da4, eax=OBJ, edx=0, ebx=0x633023, ecx=0x39, args=(0,))
        st=OBJ+4; kind=c.r8(st+0x34e)
        c.w8(OBJ+0x11458,0)
        if not (5<=kind<=10):
            rec=st+0x68d4+c.r16(st+0x11c)*0x14
            c.call(0x4c6440, eax=OBJ, edx=2)
            c.call(0x451134, eax=OBJ, edx=c.r16(rec)); c.call(0x451134, eax=OBJ, edx=c.r16(rec+2))
        dig('pre')
        c.w32(0x65e050, n%3); c.w32(0x65e054, (n*7)%4)
        c.call(0x4a9e10, eax=OBJ, edx=0, ebx=0x633023, ecx=0x39, args=(0,0))
        apply52e3dc()
        dig('post')
        c.call(0x4aaa00, eax=OBJ)
    n+=1; dig(n+1)
open(out+'.obj','wb').write(c.obj())
open(out+'.glob','wb').write(c.rd(0x63305c, 0x27274))
c.call(0x4a9da4, eax=OBJ, edx=0, ebx=0x633023, ecx=0x39, args=(0,))
open(out+'.pb','wb').write(c.rd(0x633060, 0x25ee0))
n8=c.r32(0x587668); open(out+'.stats','wb').write(c.rd(c.r32(0x587680), n8*6) if n8 else b'')
print('steps',n,'finished',c.r32(OBJ+0x163cc))
