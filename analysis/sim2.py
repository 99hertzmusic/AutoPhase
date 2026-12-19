"""Per-hit lock: detect kick onsets in the lookahead, measure best angle over the kick body
(window W), glide there with a raised-cosine over P before the hit, hold until next hit."""
import numpy as np, scipy.signal as ss, sys
from sim import fs, ap_chain, lr4, RA, RB, synth, lowE

def process(bass,kick,fx=150.,win_ms=60.,glide_ms=40.,sens_db=-24.):
    lo,hi=lr4(bass,fx); I=ap_chain(lo,RB); Q=ap_chain(lo,RA); Ih=ap_chain(hi,RB)
    W=int(win_ms*fs/1000); P=int(glide_ms*fs/1000); S=int(0.005*fs); R=int(0.010*fs)
    N=len(bass); cs=lambda v: np.concatenate([[0],np.cumsum(v)])
    def wsum(v,L): c=cs(v); n=np.arange(len(v)); return c[n+1]-c[np.maximum(n+1-L,0)]
    c0=wsum(kick*I,W); c1=wsum(kick*Q,W); e5=wsum(kick*kick,S)
    thr=10**(sens_db/10); dec=np.exp(-1/(3.0*fs)); peak=1e-12
    last=-10**9; pending=[]; cur=0.; g0=g1=0.; gpos=P; th=np.zeros(N); onsets=[]
    for n in range(N):
        peak=max(e5[n],peak*dec)
        if n-last>int(0.06*fs) and e5[n]>thr*peak and e5[n]>3*e5[max(n-R,0)]+1e-12:
            last=n; pending.append(n+W); onsets.append(n-S)
        if pending and n>=pending[0]:
            pending.pop(0)
            if np.hypot(c0[n],c1[n])>0:
                tgt=np.arctan2(c1[n],c0[n]); g0=cur; g1=cur+np.angle(np.exp(1j*(tgt-cur))); gpos=0
        if gpos<P:
            gpos+=1; cur=g0+(g1-g0)*0.5*(1-np.cos(np.pi*gpos/P))
        th[n]=cur
    D=W+P; d=lambda v: np.concatenate([np.zeros(D),v[:-D]])
    return np.cos(th)*d(I)+np.sin(th)*d(Q)+d(Ih), D, th, (d(I),d(Q),d(Ih)), onsets

if __name__=="__main__":
    KW=eval('dict('+(sys.argv[1] if len(sys.argv)>1 else '')+')')
    for seed in [1,2,3]:
      for g,ke in [(1.3,55.),(1.3,82.4)]:
        kick,bass,hits=synth(seed=seed,kick_end=ke); bass*=g
        out,D,th,(I,Q,Ih),ons=process(bass,kick,**KW)
        kd=np.concatenate([np.zeros(D),kick[:-D]]); L=int(0.25*fs); o=0
        ang=np.linspace(-np.pi,np.pi,72,endpoint=False); r=[]
        for h in hits[1:]:
            s=h+D+o; es=[lowE(kd+np.cos(a)*I+np.sin(a)*Q+Ih,s,L) for a in ang]
            r.append((10*np.log10(lowE(kick+bass,h+o,L)/max(es)),10*np.log10(lowE(kd+out,s,L)/max(es)),10*np.log10(min(es)/max(es))))
        r=np.array(r); sp=np.abs(np.diff(th))*fs/(2*np.pi)
        # rotation speed while the kick body plays (should be ~0: angle held during hits)
        inhit=np.zeros(len(th),bool)
        for h in hits: inhit[h+D:h+D+int(0.15*fs)]=True
        print("seed%d kick%4.1f | onsets %d/%d | dry %.2f/%.2f  proc %.2f/%.2f  worst %.2f | peak rot %.1f Hz, in-hit %.2f Hz"%(seed,ke,len(ons),len(hits),r[:,0].mean(),r[:,0].min(),r[:,1].mean(),r[:,1].min(),r[:,2].mean(),sp.max(),sp[inhit[1:]].max()))
