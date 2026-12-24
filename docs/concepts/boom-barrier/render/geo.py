import numpy as np, math
X,Y,Z=np.eye(3)
STEEL,PAINT,DARK,LIGHT,HOLO,HAZ,ASPH,CONC,LINE,GLASS,SEC,RUB,GRASS=range(13)
class Mesh:
    def __init__(s): s.t=[]
    def tri(s,p,n,m,uv=((0,0),(0,0),(0,0))):
        s.t.append(np.concatenate([np.ravel(p),np.ravel(n),np.ravel(uv),[m]]))
    def quad(s,p,n,m,uv=((0,0),)*4):
        s.tri([p[0],p[1],p[2]],[n[0],n[1],n[2]],m,[uv[0],uv[1],uv[2]]); s.tri([p[0],p[2],p[3]],[n[0],n[2],n[3]],m,[uv[0],uv[2],uv[3]])
    def add(s,o,f=None,off=(0,0,0),rot=0):
        if not o.t: return
        a=np.array(o.t); c,sn=math.cos(rot),math.sin(rot); R=np.array([[c,-sn,0],[sn,c,0],[0,0,1]])
        a[:,:9]=(a[:,:9].reshape(-1,3)@R.T+np.array(off)).reshape(-1,9); a[:,9:18]=(a[:,9:18].reshape(-1,3)@R.T).reshape(-1,9)
        s.t+=list(a)
    def save(s,f): np.array(s.t,dtype=np.float32).tofile(f)
HF,HH=32.,88.   # hinge face / height: as in the mod
def arm(M,length=330):
    L=length; T,H=3,6
    q=lambda a,b:M.quad([a,a+Y*L,b+Y*L,b],[X]*4,HOLO,[(0,0),(L/100,0),(L/100,1),(0,1)])
    c=lambda x,z:np.array([x,HF,HH+z],float)
    q(c(T,-H),c(T,H)); q(c(-T,-H),c(-T,H)); q(c(-T,H),c(T,H)); q(c(-T,-H),c(T,-H))
def ground(M,y0=-45,far=2400):
    def flat(a,b,c,d,z,m): M.quad([(a,b,z),(c,b,z),(c,d,z),(a,d,z)],[Z]*4,m)
    flat(-far,y0,far,860,0,ASPH); M.quad([(-far,y0,0),(far,y0,0),(far,y0,-40),(-far,y0,-40)],[-Y]*4,CONC)
    flat(-far,-900,far,y0+1,-40,CONC); flat(-90000,-90000,90000,90000,-60,GRASS); flat(-far,42,far,52,.15,LINE); flat(-far,780,far,790,.15,LINE)
