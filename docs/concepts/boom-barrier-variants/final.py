from shot import *
import time
from PIL import Image,ImageDraw,ImageFont
import glob
fb=[p for p in glob.glob('/usr/share/fonts/**/*.ttf',recursive=True) if 'Bold' in p and ('LiberationSans-' in p or 'DejaVuSans-' in p or 'Inter' in p)][0]
F=lambda s:ImageFont.truetype(fb,s)
def label(d,x,y,t,s): 
    b=d.textbbox((x,y),t,font=F(s)); d.rounded_rectangle((b[0]-12,b[1]-8,b[2]+12,b[3]+8),8,fill=(18,20,24)); d.text((x,y),t,font=F(s),fill=(245,245,245))
t=time.time()
V=dict(a=(variant_a,'1  Cabinet',(200,170,128),(0,18,92)),b=(variant_b,'2  Blade',(200,170,128),(0,14,90)),c=(variant_c,'3  Projector',(200,170,128),(0,10,84)))
for k,(f,n,cc,ct) in V.items():
    M=Mesh(); f(M); G=Mesh(); G.t=list(M.t); ground(G)       # drawn back: no arm
    A=Mesh(); A.t=list(M.t); arm(A,740); ground(A)
    render(A,'f_'+k,1080,1080,150,(255,190,150),(0,18,58),32,'closed')
    render(G,'b_'+k,540,536,150,(-190,-250,165),(0,0,58),29,'open',(-.35,-.75,.55))
    render(A,'d_'+k,540,536,150,cc,ct,17,'auto')
    im=Image.new('RGB',(1628,1080),(18,20,24)); im.paste(Image.open('f_'+k+'.png'),(0,0)); im.paste(Image.open('b_'+k+'.png'),(1088,0)); im.paste(Image.open('d_'+k+'.png'),(1088,544))
    d=ImageDraw.Draw(im); label(d,28,26,n,38); label(d,28,1030,'Always closed (red)',20); label(d,1106,496,'Back, always open (green)',18); label(d,1106,1040,'Head, automatic (orange)',18)
    im.save('barrier-'+n.split()[1].lower()+'.png'); print(k,time.time()-t,flush=True)
M=Mesh(); ground(M)
fs=[current,variant_a,variant_b,variant_c]
for i,f in enumerate(fs):
    m=Mesh(); f(m); arm(m,740); M.add(m,off=(-210+i*140,0,0))
# road side view, from the arms' far side
render(M,'line',1700,820,150,(0,560,215),(0,0,48),24,'auto',(.45,.70,.55))
im=Image.open('line.png'); im.save('barrier-lineup.png'); print(time.time()-t)
