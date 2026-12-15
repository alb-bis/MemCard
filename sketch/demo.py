"""MemCard audio sketch (on the computer, not on the FM-1). Usage: python3 sketch/demo.py -> build/demo.wav
Needs ffmpeg, numpy, scipy, and the pad samples (not in the repository: put Dream_Pad_01, Cream_Pad_01 and CFVA_Single_Note_B_03 in samples/pads/)."""
import numpy as np,subprocess
from scipy.signal import butter,sosfilt,fftconvolve
from scipy.io import wavfile
from pathlib import Path
import tempfile
sr=22050;ROOT=Path(__file__).resolve().parent.parent;TMP=Path(tempfile.mkdtemp());rng=np.random.default_rng(5)
size=0
def load(n,dur=None):
    src=str(ROOT/'samples'/('breaks' if n in ('Obsidian_168.wav','Frantic_180.wav') else 'pads')/n)
    global size
    subprocess.run(['ffmpeg','-v','error','-y','-i',src,'-ac','1','-ar','22050']+(['-t',str(dur)] if dur else [])+['-c:a','adpcm_ima_wav',str(TMP/'t.wav')],check=True)
    subprocess.run(['ffmpeg','-v','error','-y','-i',str(TMP/'t.wav'),'-c:a','pcm_s16le',str(TMP/'u.wav')],check=True)
    x=wavfile.read(TMP/'u.wav')[1]/32768.; size+=len(x)//2; return x/abs(x).max()
def looped(x,start=.5,xf=.6):
    s=x[int(start*sr):];n=int(xf*sr);w=np.linspace(0,np.pi/2,n);body=s[:-n].copy()
    body[:n]=body[:n]*np.sin(w)+s[-n:]*np.cos(w);return body
dream=looped(load('Dream_Pad_01_single_note.wav',3))
cream=looped(load('Cream_Pad_01_single_note.wav',3.5))
cf=load('CFVA_Single_Note_B_03.wav',3)
b1=load('Obsidian_168.wav');b2=load('Frantic_180.wav')
bpm=170;bar=240/bpm;N=int(sr*(16*bar+4))
pad=np.zeros((N,2));dr=np.zeros((N,2));bell=np.zeros((N,2));sub=np.zeros(N)
chords=[(38,[62,65,69,72,76]),(34,[58,62,65,69,72]),(31,[58,62,65,67,69]),(33,[57,60,64,67,71])]
def play(x,ratio,n,loop=True):
    p=np.arange(n)*ratio
    if loop:p=p%(len(x)-1)
    else:p=p[p<len(x)-1]
    return np.interp(p,np.arange(len(x)),x)
def add(b,at,s,g):
    i=int(at*sr);s=s[:N-i];b[i:i+len(s)]+=s[:,None]*np.array(g)
def env(n,a,r):
    e=np.ones(n);A=int(a*sr);R=int(r*sr);e[:A]*=np.linspace(0,1,A)**1.5;e[-R:]*=np.linspace(1,0,R)**1.5;return e
for k in range(8):
    root,ch=chords[k%4];at=k*2*bar;n=int((2*bar+1)*sr)
    for j,note in enumerate(ch):
        x,base=(dream,57) if note<66 else (cream,69)
        for det,g in [(-.07,(1,.25)),(.07,(.25,1))]:
            add(pad,at,play(x,2**((note-base+det)/12),n)*env(n,.7,1.1)*.055,g)
    m=int(2*bar*sr);sub[int(at*sr):][:m]+=np.sin(2*np.pi*440*2**((root-69)/12)*np.arange(m)/sr)*env(m,.02,.12)*.085
    if k>=1:
        for j,(beat,i) in enumerate([(1.5,4),(3,2),(5.5,3)]):
            s=play(cf,2**((ch[i]-59)/12),int(1.3*sr),False);s=s*env(len(s),.01,.6)*.16
            add(bell,at+beat*bar/4,s,(1,.3) if j%2 else (.3,1))
# beat: 2 bars per loop; the 180 one slowed down to 170
hp=butter(2,60,'highpass',fs=sr,output='sos')
for k in range(2,8):
    x=b1 if k<5 else b2
    s=play(x,1 if k<5 else 170/180,int(2*bar*sr),False)
    add(dr,k*2*bar,sosfilt(hp,s)*.55,(1,1))
def verb(x,sec,mix):
    t=np.arange(int(sec*sr))/sr;o=x.copy();lp=butter(2,4500,fs=sr,output='sos')
    for c in range(2):
        ir=sosfilt(lp,rng.standard_normal(len(t)))*np.exp(-t*6.9/sec);ir/=np.sqrt((ir**2).sum())
        o[:,c]+=fftconvolve(x[:,c],ir)[:N]*mix
    return o
duck=np.ones(N)
env_d=sosfilt(butter(1,12,fs=sr,output="sos"),abs(dr[:,0]));duck=1-.45*np.clip(env_d/(np.percentile(env_d[env_d>1e-4],95)),0,1)
m=verb(pad,3.5,.7)+verb(bell,3,1)+verb(dr,1.2,.12)+sub[:,None]
m=m/abs(m).max()*.9*env(N,.05,3)[:,None]
(ROOT/'build').mkdir(exist_ok=True);wavfile.write(ROOT/'build'/'demo.wav',sr,(m*32767).astype(np.int16))
print('KB of samples',size/1024,'s',N/sr)
