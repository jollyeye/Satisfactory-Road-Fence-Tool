import sys,subprocess,numpy as np,cv2,os
from geo import *
MODES=dict(auto=(1.,.20,.0),open=(.05,1.,.12),closed=(1.,.03,.02))
def render(M,name,W,H,spp,cam,tgt,fov,mode='auto',sun=(.80,.30,.50),lens=None,paint=(.91,.32,.06)):
    M.save(name+'.bin'); subprocess.run(['./pt',name+'.bin',name+'.raw',*map(str,(W,H,spp,*cam,*tgt,fov,*MODES[mode],*sun,*(lens or MODES[mode]),*paint))],check=True)
    a=np.fromfile(name+'.raw',np.float32).reshape(H,W,3); os.remove(name+'.raw')
    a=a*.40
    s=cv2.resize(np.clip(a-1.35,0,6),(W//4,H//4),interpolation=cv2.INTER_AREA); g=sum(w*cv2.GaussianBlur(s,(0,0),k*W/1100) for w,k in((.30,2.),(.16,6.),(.08,16.)))
    a=a+cv2.resize(g,(W,H)); a*=.95; a=(a*(2.51*a+.03))/(a*(2.43*a+.59)+.14); a=np.clip(a,0,1)**(1/2.2)
    cv2.imwrite(name+'.png',(a[:,:,::-1]*255+.5).astype(np.uint8))
