import numpy as np, sim
from sim import *
def run(seed,bass_gain,kick_end,**kw):
    kick,bass,hits=synth(seed=seed,kick_end=kick_end); bass*=bass_gain
    out,W,th,(I,Q,Ih)=process(bass,kick,**kw)
    kd=np.concatenate([np.zeros(W),kick[:-W]]); L=int(0.15*fs)
    angles=np.linspace(-np.pi,np.pi,72,endpoint=False); r=[]
    for h in hits[1:]:
        s=h+W+int(0.02*fs); es=[lowE(kd+np.cos(a)*I+np.sin(a)*Q+Ih,s,L) for a in angles]
        r.append((10*np.log10(lowE(kick+bass,h+int(0.02*fs),L)/max(es)),10*np.log10(lowE(kd+out,s,L)/max(es)),10*np.log10(min(es)/max(es))))
    r=np.array(r); dth=np.abs(np.angle(np.exp(1j*np.diff(th))))*fs/(2*np.pi)
    return r,dth.max()
import sys
KW=eval('dict('+(sys.argv[1] if len(sys.argv)>1 else '')+')')
for seed in [1,2,3]:
  for g,ke in [(1.3,55.),(1.3,82.4)]:
    r,mx=run(seed,g,ke,**KW)
    print("seed%d gain%.1f kick%4.1f | dry %.2f/%.2f  proc %.2f/%.2f  worst-ang %.2f | max rot speed %.1f Hz"%(seed,g,ke,r[:,0].mean(),r[:,0].min(),r[:,1].mean(),r[:,1].min(),r[:,2].mean(),mx))
