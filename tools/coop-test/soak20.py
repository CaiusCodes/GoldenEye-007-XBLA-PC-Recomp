# soak20.py <tooldir> <mp-test> <shots dir with winshot.py> <tag> <stage,...>: per mission, 2 copies (coopn.sh): a minute
# of both Bonds walking and turning, checks (crash, chr hits on a Bond, guards, objectives on both PCs), the host's test end, the debrief on both.
import sys,time,os,subprocess,random,glob,math; sys.path.insert(0,sys.argv[1]); sys.path.insert(0,sys.argv[3])
from objlib import *; from natlib import *
TOOLS,M,S,tag=sys.argv[1],sys.argv[2].rstrip('/')+'/',sys.argv[3],sys.argv[4]
stages=[int(s) for s in sys.argv[5].split(',')]
def lastlog(c): return sorted(glob.glob(M+c+'/logs/*.log'), key=os.path.getmtime)[-1]
def lines(c, pat): return [l.rstrip() for l in open(lastlog(c),encoding='utf-8',errors='replace') if pat in l]
for st in stages:
    name='%s%d'%(tag,st)
    env=dict(os.environ, NET_STAGE=str(st))
    r=subprocess.run(['bash','coopn.sh','2',name,'--ge_coop_test_difficulty=0','--ge_coop_skip_intro=true','--ge_coop_test_god=true'],cwd=TOOLS,env=env,capture_output=True,text=True,timeout=700)
    print('== stage', st, (r.stdout.strip().splitlines() or ['?'])[-1], flush=True)
    try: P=Pair(M, S, name)
    except Exception as e: print('  attach failed', e); continue
    h,g=P.h,P.g
    t0=time.time()
    while time.time()-t0<150 and not (h.u32(0x82F1F920)==4 and g.u32(0x82F1F920)==4): time.sleep(0.5)
    if not (h.u32(0x82F1F920)==4 and g.u32(0x82F1F920)==4): print('  never reached first person', h.u32(0x82F1F920), g.u32(0x82F1F920)); continue
    start=[bpos(h,0), bpos(g,1)]
    t0=time.time(); k=0
    while time.time()-t0<60:
        for x in (h,g):
            if random.random()<0.35: x.send('R=%d,0,%d'%(random.choice([-16000,16000]), random.randint(3,10)))
            else: x.send('L=0,32767,25')
        k+=1; time.sleep(0.6)
        if not (h.alive() if hasattr(h,'alive') else True): break
    moved=[d2(start[0],bpos(h,0)), d2(start[1],bpos(g,1))]
    P.shot('play')
    ho=(lines('COOPA','GECOOP objectives: status') or ['-'])[-1].split('status')[-1][:6]
    go=(lines('COOPB','objectives from the host: status') or ['-'])[-1].split('status')[-1][:6]
    ally=[l for l in lines('COOPA','GECOOP damage:') if 'type 6' in l]
    bd=lines('COOPA','bond damage'); crash=lines('COOPA','Game crashed')+lines('COOPB','Game crashed')
    gn=len(chrs(h)); gg=len(chrs(g))
    print('  moved %.0f / %.0f, guards host %d guest %d, objectives host%s guest%s, Bond damage lines %d, chr-damage on a Bond %d, crashes %d'%(moved[0],moved[1],gn,gg,ho,go,len(bd),len(ally),len(crash)), flush=True)
    for l in ally[:3]: print('   ', l.split('GECOOP')[-1])
    h.send('CVAR=ge_coop_test_end_complete=true'); time.sleep(0.3); h.send('CVAR=ge_coop_test_end_level=true')
    t0=time.time(); seen=set()
    while time.time()-t0<40:
        mh,mg=h.u32(0x8272B35C),g.u32(0x8272B35C)
        seen.add((mh,mg))
        if mh in (13,14) and mg in (13,14): break
        time.sleep(0.3)
    time.sleep(1.5); P.shot('debrief')
    print('  end: menus host %d guest %d (stage %s/%s)'%(h.u32(0x8272B35C),g.u32(0x8272B35C),h.stage(),g.stage()), flush=True)
