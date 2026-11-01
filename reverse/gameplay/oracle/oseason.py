from comp import *
import sys, struct
def nums(s): return [int(x,0) for x in s.split(',') if x] if s else []
def fnv(b):
    h=1469598103934665603
    for c in b: h=((h^c)*1099511628211)&0xffffffffffffffff
    return h
c=Comp()
out=sys.argv[1]; t=int(sys.argv[2]); teams=nums(sys.argv[3])
extra={}
if len(sys.argv)>4: e=nums(sys.argv[4]); extra={e[i]:e[i+1] for i in range(0,len(e),2)}
if len(sys.argv)>5: extra[0x5c]=b''.join(struct.pack('<H',x) for x in nums(sys.argv[5]))
maxsteps=int(sys.argv[6]) if len(sys.argv)>6 else 5000
c.create(t, teams, extra=extra)
log=open(out+'.log','w')
def dig(k): log.write('%d %016x %016x\n'%(k,fnv(c.obj()),fnv(c.rd(0x63305c,0x27274)))); log.flush()
dig(0)
c.call(0x4aaa00, eax=OBJ); dig(1)
n=0
while c.r32(OBJ+0x163cc)==0 and n<maxsteps:
    if c.r32(OBJ+0x114ec):
        c.w32(OBJ+0x114ec,0); c.call(0x4aaa00, eax=OBJ)
    else:
        c.call(0x4ab5cc, eax=OBJ); c.call(0x4aaa00, eax=OBJ)
    n+=1; dig(n+1)
open(out+'.obj','wb').write(c.obj())
open(out+'.glob','wb').write(c.rd(0x63305c, 0x27274))
n8=c.r32(0x587668); open(out+'.stats','wb').write(c.rd(c.r32(0x587680), n8*6) if n8 else b'')
print('steps',n,'finished',c.r32(OBJ+0x163cc))
