# Chr helpers for the co-op tests (soak20.py and the ally checks): chrs by body (chr+15), Bond positions, an ally watch.
import math, time
def chrs(x, body=None):
    out=[]; prop=x.u32(0x82F3038C); k=0
    while prop and k<3000:
        if x.u8(prop)==3:
            c=x.u32(prop+8)
            if c and (body is None or x.u8(c+15)==body):
                out.append((prop,c,(x.f32(prop+12),x.f32(prop+16),x.f32(prop+20)),x.u8(c+7)))
        prop=x.u32(prop+40); k+=1
    return out
def find_body(x, body):
    l=chrs(x, body); return l[0] if l else None
def bpos(x,i):
    p=x.u32(0x82F1FA98+4*i); pr=x.u32(p+428); return (x.f32(pr+12),x.f32(pr+16),x.f32(pr+20))
def d2(a,b): return math.hypot(a[0]-b[0],a[2]-b[2])
def watch(h, g, body, secs, tag, step=1.0):
    t0=time.time(); last=None
    while time.time()-t0<secs:
        n=find_body(h, body); ng=find_body(g, body)
        hp,gp=bpos(h,0),bpos(h,1)
        if n:
            s='%s %5.1f nat act %2d at %6.0f %6.0f | to host %5.0f to guest %5.0f | guest copy %s'%(tag,time.time()-t0,n[3],n[2][0],n[2][2],d2(n[2],hp),d2(n[2],gp), ('%5.0f off'%d2(n[2],ng[2])) if ng else 'none')
        else: s='%s %5.1f nat gone'%(tag,time.time()-t0)
        print(s, flush=True); time.sleep(step)
