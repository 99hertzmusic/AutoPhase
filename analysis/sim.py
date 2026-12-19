"""Reference model of the AutoPhase phase-lock DSP + a synthetic kick/bass test.
Bass = main input, kick = sidechain. Bass low band is rotated by a time-varying angle
chosen to maximise correlation with the kick over a lookahead window."""
import numpy as np, scipy.signal as ss
fs=48000
RA=[0.137654,0.685007,3.14666,26.061058]; RB=[0.038371,1.459838,0.317797,7.264585]
FC=np.sqrt(15*1500.)

def ap_chain(x,ratios):
    for r in ratios:
        wc=2*np.pi*FC*r; k=np.tan(wc/(2*fs))   # prewarped BLT of (s-wc)/(s+wc) -> (a - z^-1)/(1 - a z^-1)... sign below
        a=(1-k)/(1+k)
        x=ss.lfilter([a,-1],[1,-a],x)          # H(z)=(a - z^-1)/(1 - a z^-1)
    return x
def lr4(x,fx):
    b,a=ss.butter(2,fx/(fs/2)); bh,ah=ss.butter(2,fx/(fs/2),'high')
    return ss.lfilter(b,a,ss.lfilter(b,a,x)), -ss.lfilter(bh,ah,ss.lfilter(bh,ah,x))*-1

def process(bass,kick,fx=150.,win_ms=40.,glide_ms=15.,gate_db=-12.,max_shift_hz=8.):
    lo,hi=lr4(bass,fx)
    I=ap_chain(lo,RB); Q=ap_chain(lo,RA); Ih=ap_chain(hi,RB)
    W=int(win_ms*fs/1000)
    cs=lambda v: np.concatenate([[0],np.cumsum(v)])
    def wsum(v): c=cs(v); n=np.arange(len(v)); return c[n+1]-c[np.maximum(n+1-W,0)]
    c0=wsum(kick*I); c1=wsum(kick*Q); ek=wsum(kick*kick); eb=wsum(I*I+Q*Q)/2
    alpha=1-np.exp(-1/(glide_ms*fs/1000)); peakDecay=np.exp(-1/(2.0*fs))
    gate=10**(gate_db/10)
    maxStep=2*np.pi*max_shift_hz/fs
    target=0.; cur=0.; peak=1e-12; th=np.zeros(len(bass))
    for n in range(len(bass)):
        peak=max(ek[n],peak*peakDecay)
        m=np.hypot(c0[n],c1[n])
        if ek[n]>gate*peak and m>0.2*np.sqrt(ek[n]*eb[n]+1e-20):
            target=np.arctan2(c1[n],c0[n])
        e=np.angle(np.exp(1j*(target-cur)))          # shortest way round
        cur+=np.clip(alpha*e,-maxStep,maxStep)
        th[n]=cur
    d=lambda v: np.concatenate([np.zeros(W),v[:-W]])
    out=np.cos(th)*d(I)+np.sin(th)*d(Q)+d(Ih)
    return out,W,th,(d(I),d(Q),d(Ih))

def synth(seed=1,bpm=124,bars=4,kick_end=55.,notes=None):
    rng=np.random.default_rng(seed); beat=60/bpm; N=int(bars*4*beat*fs)
    t=np.arange(int(0.35*fs))/fs
    f=kick_end+ (180-kick_end)*np.exp(-t/0.025); ph=2*np.pi*np.cumsum(f)/fs
    k1=np.sin(ph)*np.exp(-t/0.12)*0.8
    kick=np.zeros(N); hits=[]
    for b in range(bars*4):
        s=int(b*beat*fs); hits.append(s); kick[s:s+len(k1)]+=k1[:N-s]
    notes=notes or [55,55*2**(3/12),55*2**(7/12)/2*1.0,55*2**(10/12)/2*1.0]   # A1 C2 E1 G1, all in key
    bass=np.zeros(N); ph=rng.uniform(0,2*np.pi)
    for i in range(N):
        nf=notes[int(i/(fs*beat*1.5))%4]       # notes change every 1.5 beats -> drifts vs kicks
        ph+=2*np.pi*nf/fs
        bass[i]=0.6*np.sin(ph)+0.15*np.sin(2*ph+0.3)+0.05*np.sin(3*ph)
    return kick,bass,hits

def lowE(x,s,L):
    b,a=ss.butter(4,150/(fs/2)); return np.sum(ss.lfilter(b,a,x)[s:s+L]**2)

if __name__=="__main__":
    kick,bass,hits=synth()
    out,W,th,(I,Q,Ih)=process(bass,kick)
    kd=np.concatenate([np.zeros(W),kick[:-W]])   # host PDC delays the kick track by our latency
    L=int(0.08*fs); rows=[]
    angles=np.linspace(-np.pi,np.pi,72,endpoint=False)
    for h in hits[1:]:
        s=h+W
        dry=lowE(kick[h-0:]+bass[h:],0,L) if False else lowE(kick+bass,h,L)
        proc=lowE(kd+out,s,L)
        es=[lowE(kd+np.cos(a)*I+np.sin(a)*Q+Ih,s,L) for a in angles]
        rows.append((10*np.log10(dry/max(es)),10*np.log10(proc/max(es)),10*np.log10(min(es)/max(es))))
    r=np.array(rows)
    print("dB below best-possible low end per kick hit (0 = perfect)")
    print(" dry  : mean %.2f worst %.2f"%(r[:,0].mean(),r[:,0].min()))
    print(" proc : mean %.2f worst %.2f"%(r[:,1].mean(),r[:,1].min()))
    print(" (worst-angle reference: mean %.2f)"%r[:,2].mean())
    # null test: theta=0 path must be allpass-flat in magnitude
    imp=np.zeros(8192); imp[0]=1; lo,hi=lr4(imp,150); y=ap_chain(lo,RB)+ap_chain(hi,RB)
    H=np.abs(np.fft.rfft(y)); print(" theta=0 magnitude ripple: %.4f dB"%(20*np.log10(H.max()/H.min())))
