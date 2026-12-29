"""analyse.py - numbers from rig runs (tests/rig).
  analyse.py RUN [-s SECTION] [-n 15]              frame statistics per section, list of hitches
  analyse.py RUN --cmp RUN2 [RUN3 ...] [-s SEC]    the same statistics side by side (first run = 100 %)
  analyse.py RUN --sections A B ...                compare sections of one run
  analyse.py RUN --hitch K|worst [-t THREAD]       profiled run: call tree of frame K (the frame number in the hitch list)
  analyse.py RUN --median [-t THREAD]              call tree of the ordinary frames (0.9-1.1 x median)
  analyse.py RUN --hot [-t THREAD]                 functions by own time and by time incl. callees, ordinary frames against long frames
  options: --min PCT smallest branch shown (default 3), --depth N (default 40), --symbols FILE
RUN is a folder in runs\\ or a path. THREAD is part of a name: GameThread (default), RenderThread, RHIThread, RHISub, Foreground, Background, Async, all.
Times in trees are milliseconds: each sample stands for the time until the next sample of the same thread.
Record format of profile.bin: <qpc i64, frame u32, thread u8, n u8, flags u16 (1 = same stack as the thread's last sample), exact u32, pad u32> + n * u32,
innermost function first. Values: function RVA in the game; 0xC0000000 | module << 24 | rva >> 4 for another module."""
import sys,os,csv,struct,argparse,bisect,collections
S=os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','..'))   # the repository
def folder(r):
    for p in (r,os.path.join(S,'runs',r)):
        if os.path.exists(os.path.join(p,'frames.csv')): return p
    sys.exit('no frames.csv in '+r)
class Run: pass
def load(r):
    d=folder(r); R=Run(); R.dir=d; R.name=os.path.basename(d.rstrip('/\\'))
    R.rows=[]
    for x in csv.DictReader(open(os.path.join(d,'frames.csv'),newline='')):
        if x['qpc'] is None: continue   # a line cut off by a kill
        f={k:(v if k=='section' else float(v)) for k,v in x.items()}; f['frame']=int(f['frame']); f['qpc']=int(x['qpc']); R.rows.append(f)
    return R
def secs(R):
    o=[]
    for f in R.rows:
        if f['section'] and f['section'] not in o: o.append(f['section'])
    return o
def pick(R,sec): return [f for f in R.rows if (f['section']==sec if sec else f['section'])]
def pct(v,p): return v[min(len(v)-1,int(p*len(v)))]
COLS=['frames','secs','avg fps','p50 ms','p99','p99.9','max','1% low fps','>16.7','>25','>33','>50','>100','stutter ms','GT p50','RT p50','RHI p50','GPU p50']
def stats(fr):
    v=sorted(f['ms'] for f in fr); t=sum(v); med=pct(v,.5); w=v[-max(1,len(v)//100):]
    m=lambda k: pct(sorted(f[k] for f in fr),.5)
    return [len(v),t/1000,1000*len(v)/t,med,pct(v,.99),pct(v,.999),v[-1],1000*len(w)/sum(w)]+[sum(x>l for x in v) for l in (16.7,25,33.3,50,100)]+[sum(max(0,x-1.5*med) for x in v),m('gt'),m('rt'),m('rhi'),m('gpu')]
def table(names,st,rel=False):
    w=max(12,max(map(len,names))+2)
    print(' '*12+''.join(n.rjust(w) for n in names))
    for i,c in enumerate(COLS):
        s=''
        for j,x in enumerate(st):
            t='%.2f'%x[i] if isinstance(x[i],float) else str(x[i])
            if rel and j and st[0][i] and i>1: t+=' %+.0f%%'%(100*x[i]/st[0][i]-100)
            s+=t.rjust(w)
        print(c.ljust(12)+s)
def hitches(R,fr,n):
    med=pct(sorted(f['ms'] for f in fr),.5); lim=max(2*med,med+5)
    h=[f for f in fr if f['ms']>lim]
    print(f'\n{len(h)} frames over {lim:.1f} ms; the {min(n,len(h))} longest:   (thread times: the engine\'s "stat unit" numbers; it publishes them 1-3 frames later, so render/rhi/gpu are the highest of the next 3 frames)')
    print('  frame      t s       ms     game  (work)   render      rhi      gpu   levels  objects +-    position')
    I={f['frame']:i for i,f in enumerate(R.rows)}
    for f in sorted(sorted(h,key=lambda f:-f['ms'])[:n],key=lambda f:f['frame']):
        i=I[f['frame']]; p=R.rows[max(0,i-1)]; nx=R.rows[i+1:i+2] or [f]; n3=R.rows[i+1:i+4] or [f]
        g=lambda k,r: max(x[k] for x in r)
        print('%7d %8.2f %8.1f %8.1f %7.1f %8.1f %8.1f %8.1f %5d%+3d %8d%+6d   %.0f %.0f %.0f'%(f['frame'],f['t'],f['ms'],g('gt_crit',nx),g('gt',nx),g('rt',n3),g('rhi',n3),g('gpu',n3),f['levels'],f['levels']-p['levels'],f['objects'],f['objects']-p['objects'],f['x'],f['y'],f['z']))
# ---- profile ----
def exports(path):
    try: b=open(path,'rb').read()
    except OSError: return []
    pe=struct.unpack_from('<I',b,0x3c)[0]; n=struct.unpack_from('<H',b,pe+6)[0]; so=pe+24+struct.unpack_from('<H',b,pe+20)[0]
    sec=[struct.unpack_from('<IIII',b,so+40*i+8) for i in range(n)]
    def off(r):
        for vs,va,rs,rp in sec:
            if va<=r<va+max(vs,rs): return rp+r-va
    e=struct.unpack_from('<I',b,pe+24+112)[0]; o=off(e) if e else None
    if o is None: return []
    nf,nn,af,an,ao=struct.unpack_from('<IIIII',b,o+20); out=[]
    for i in range(nn):
        k=off(struct.unpack_from('<I',b,off(an)+4*i)[0]); od=struct.unpack_from('<H',b,off(ao)+2*i)[0]
        out.append((struct.unpack_from('<I',b,off(af)+4*od)[0],b[k:b.index(b'\0',k)].decode('latin1')))
    return sorted(out)
class Names:
    def __init__(s,mods,sym):
        s.mods=mods; s.exp={}; s.sym={}
        for p in ([sym] if sym else [os.path.join(S,'symbols.tsv')]):
            if os.path.exists(p):
                for l in open(p,encoding='utf-8',errors='replace'):
                    a=l.rstrip('\n').split('\t')
                    try: s.sym[int(a[0],16)]=a[1]
                    except (ValueError,IndexError): pass
    def __call__(s,v):
        if v==0xFFFFFFFF: return '?'
        if v<0xC0000000: return '%x %s'%(v,s.sym[v]) if v in s.sym else '%x'%v
        m=v>>24&63; r=(v&0xFFFFFF)<<4; path=s.mods.get(m,'?'); base=os.path.basename(path)
        if m not in s.exp: s.exp[m]=exports(path)
        e=s.exp[m]; i=bisect.bisect_right(e,(r+15,'~'))-1
        return base+'!'+(e[i][1]+('+%x'%(r-e[i][0]) if r-e[i][0]>15 else '') if i>=0 and r-e[i][0]<0x2000 else '%x'%r)
def profile(R):
    m=os.path.join(R.dir,'profile_meta.txt')
    if not os.path.exists(m): sys.exit('this run has no profile (use a script with "profile on")')
    th={}; mods={}
    for l in open(m,encoding='utf-8',errors='replace'):
        a=l.rstrip('\n').split('\t')
        if a[0]=='freq': R.freq=int(a[1])
        elif a[0]=='thread': th[int(a[1])]=a[4]
        elif a[0]=='module': mods[int(a[1])]=a[4]
    b=open(os.path.join(R.dir,'profile.bin'),'rb').read(); o=0; last={}; out=collections.defaultdict(list)
    while o+24<=len(b):
        q,fr,t,n,fl,ex,_=struct.unpack_from('<qIBBHII',b,o); o+=24
        if fl&1: st=last.get(t,())
        else: st=struct.unpack_from('<%dI'%n,b,o); o+=4*n; last[t]=st
        out[t].append((q,st))
    R.threads=th; R.mods=mods; R.samples=out
def span(R,frames,want):
    """(ms, stack) of every sample of the wanted threads inside the given frames"""
    ends=[f['qpc'] for f in R.rows]; ok={f['frame'] for f in frames}
    for t,v in R.samples.items():
        nm=R.threads.get(t,'?')
        if want!='all' and want.lower() not in nm.lower(): continue
        v.append((v[-1][0],()))
        for (q,st),(q2,_) in zip(v,v[1:]):
            ms=(q2-q)*1000/R.freq
            if ms>50: ms=1
            i=bisect.bisect_left(ends,q)   # frame i ends at ends[i]
            if i<len(ends) and R.rows[i]['frame'] in ok: yield ms,(nm if want.lower()!='gamethread' else None),st
        v.pop()
def tree(R,frames,want,names,mn,depth,per):
    root=[0,{}]; own=collections.Counter()
    for ms,nm,st in span(R,frames,want):
        ms/=per; root[0]+=ms; n=root
        for f in ((nm,) if nm else ())+tuple(reversed(st)):
            n=n[1].setdefault(f,[0,{}]); n[0]+=ms
    print(f'{root[0]:.2f} ms sampled'+(f' per frame ({per} frames)' if per>1 else ''))
    lim=root[0]*mn/100
    def show(n,ind):
        for f,c in sorted(n[1].items(),key=lambda x:-x[1][0]):
            if c[0]<lim: continue
            path=[f]; k=c     # a chain without branches is written on one line
            while len(k[1])==1 and next(iter(k[1].values()))[0]>k[0]*.97 and len(path)<60: g,k=next(iter(k[1].items())); path.append(g)
            t=[x if isinstance(x,str) else names(x) for x in path]
            if len(t)>5: t=t[:2]+[f'...{len(t)-4}...']+t[-2:]
            selfms=k[0]-sum(x[0] for x in k[1].values())
            print('%s%.2f  %s%s'%('  '*ind,c[0],' > '.join(t),'   [own %.2f]'%selfms if selfms>=lim else ''))
            if ind<depth: show(k,ind+1)
    show(root,0)
def hot(R,groups,want,names,n=45):
    res=[]
    for fr in groups:
        own=collections.Counter(); inc=collections.Counter()
        for ms,_,st in span(R,fr,want):
            ms/=max(1,len(fr))
            if st: own[st[0]]+=ms
            for f in set(st): inc[f]+=ms
        res.append((own,inc))
    for k,t in ((0,'own time'),(1,'time including callees')):
        print(f'\n{t}, ms per frame: ordinary frames | long frames | difference   (sorted by difference)')
        a,b=res[0][k],res[1][k]
        for f in sorted(set(a)|set(b),key=lambda f:-abs(b[f]-a[f]))[:n]: print('%9.3f %9.3f %+9.3f  %s'%(a[f],b[f],b[f]-a[f],names(f)))
def main():
    p=argparse.ArgumentParser(usage=__doc__); a=p.add_argument
    a('run'); a('-s','--section'); a('-n',type=int,default=15); a('--cmp',nargs='+'); a('--sections',nargs='+'); a('--hitch'); a('--median',action='store_true'); a('--hot',action='store_true')
    a('-t','--thread',default='GameThread'); a('--min',type=float,default=3); a('--depth',type=int,default=40); a('--symbols')
    o=p.parse_args(); R=load(o.run)
    if o.cmp:
        rs=[R]+[load(x) for x in o.cmp]
        for s in ([o.section] if o.section else secs(R)):
            u=[(r.name,pick(r,s)) for r in rs]; u=[x for x in u if x[1]]
            print(f'\nsection {s}'); table([x[0] for x in u],[stats(x[1]) for x in u],True)
        return
    if o.sections: table(o.sections,[stats(pick(R,s)) for s in o.sections],True); return
    if o.hitch or o.median or o.hot:
        profile(R); N=Names(R.mods,o.symbols); fr=pick(R,o.section); med=pct(sorted(f['ms'] for f in fr),.5)
        norm=[f for f in fr if .9*med<=f['ms']<=1.1*med]; lng=[f for f in fr if f['ms']>max(2*med,med+5)]
        if o.hot: print(f'{len(norm)} ordinary, {len(lng)} long frames, thread {o.thread}'); hot(R,(norm,lng),o.thread,N)
        elif o.median: print(f'median {med:.2f} ms, thread {o.thread}'); tree(R,norm,o.thread,N,o.min,o.depth,len(norm))
        else:
            f=max(fr,key=lambda f:f['ms']) if o.hitch=='worst' else next(f for f in R.rows if f['frame']==int(o.hitch))
            print('frame %d: %.1f ms at %.0f %.0f %.0f, thread %s'%(f['frame'],f['ms'],f['x'],f['y'],f['z'],o.thread)); tree(R,[f],o.thread,N,o.min,o.depth,1)
        return
    ss=[o.section] if o.section else secs(R)
    if not ss: sys.exit('no sections in this run')
    table(ss,[stats(pick(R,s)) for s in ss])
    for s in ss: print(f'\n== {s}',end=''); hitches(R,pick(R,s),o.n)
if __name__=="__main__": main()
