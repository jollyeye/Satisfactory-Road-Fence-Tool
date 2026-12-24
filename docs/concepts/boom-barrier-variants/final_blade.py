from shot import *
import time
from PIL import Image,ImageDraw,ImageFont
import glob
fb=[p for p in glob.glob('/usr/share/fonts/**/*.ttf',recursive=True) if '-Bold.ttf' in p and ('LiberationSans-' in p or 'DejaVuSans-' in p or 'Inter' in p)][0]
F=lambda s:ImageFont.truetype(fb,s)
def label(d,x,y,t,s): 
    b=d.textbbox((x,y),t,font=F(s)); d.rounded_rectangle((b[0]-12,b[1]-8,b[2]+12,b[3]+8),8,fill=(18,20,24)); d.text((x,y),t,font=F(s),fill=(245,245,245))
t=time.time()
f=variant_b; M=Mesh(); f(M); G=Mesh(); G.t=list(M.t); ground(G); A=Mesh(); A.t=list(M.t); arm(A,740); ground(A)
SPP=int(sys.argv[1]); K=float(sys.argv[2]); z=lambda v:int(v*K)
render(A,'v_f',z(1080),z(1080),SPP,(255,190,150),(0,18,58),32,'closed')
render(G,'v_b',z(540),z(540),SPP,(-190,-250,165),(0,0,58),29,'open',(-.35,-.75,.55))
render(A,'v_l',z(540),z(540),SPP,(130,62,112),(19,7,88),15,'closed')
render(A,'v_v',z(540),z(540),SPP,(150,50,70),(19,-4,41),19,'closed')
render(A,'v_a',z(540),z(540),SPP,(200,170,128),(0,14,90),17,'auto')
im=Image.new('RGB',(z(2176),z(1080)),(18,20,24))
for n,x,y in(('v_f',0,0),('v_l',1088,0),('v_v',1636,0),('v_b',1088,548),('v_a',1636,548)):
    i=Image.open(n+'.png'); im.paste(i.crop((0,0,min(i.width,z(2176)-z(x)),min(i.height,z(1080)-z(y)))),(z(x),z(y)))
if K==1:
    d=ImageDraw.Draw(im); label(d,28,26,'Blade',38); label(d,28,1030,'Always closed (red)',20); label(d,1106,500,'Lens',18); label(d,1654,500,'Vent',18); label(d,1106,1038,'Back, always open (green)',18); label(d,1654,1038,'Automatic (orange)',18)
im.save('barrier-blade.png' if K==1 else 'q.png'); print(time.time()-t)
