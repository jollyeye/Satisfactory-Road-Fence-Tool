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
def outline(poly,r,seg=4):
    P=[np.array(p[:2],float) for p in poly]; rs=[p[2] if len(p)>2 else r for p in poly]; n=len(P)
    if sum(P[i][0]*P[(i+1)%n][1]-P[(i+1)%n][0]*P[i][1] for i in range(n))<0: P=P[::-1]; rs=rs[::-1]
    out=[]
    for i in range(n):
        a,b,c=P[i-1],P[i],P[(i+1)%n]; d0=(b-a)/np.linalg.norm(b-a); d1=(c-b)/np.linalg.norm(c-b)
        n0=np.array([d0[1],-d0[0]]); n1=np.array([d1[1],-d1[0]]); cr=d0[0]*d1[1]-d0[1]*d1[0]; ang=math.atan2(cr,d0@d1)
        t=min(rs[i]*abs(math.tan(ang/2)),.49*min(np.linalg.norm(b-a),np.linalg.norm(c-b))); rr=t/max(abs(math.tan(ang/2)),1e-6)
        if abs(ang)<1e-3: out.append((b,n0)); continue
        sg=1 if cr>0 else -1; cen=b-d0*t-n0*rr*sg
        for k in range(seg+1):
            q=ang*k/seg; m=np.array([n0[0]*math.cos(q)-n0[1]*math.sin(q),n0[0]*math.sin(q)+n0[1]*math.cos(q)]); out.append((cen+m*rr*sg,m))
    return out
def ears(P):
    idx=list(range(len(P))); T=[]; g=0
    def cr(a,b,c): return (b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0])
    while len(idx)>3 and g<5000:
        g+=1; ok=False
        for i in range(len(idx)):
            a,b,c=idx[i-1],idx[i],idx[(i+1)%len(idx)]
            if cr(P[a],P[b],P[c])<=1e-9:
                if abs(cr(P[a],P[b],P[c]))<=1e-9: idx.pop(i); ok=True; break
                continue
            if any(cr(P[a],P[b],P[j])>1e-9 and cr(P[b],P[c],P[j])>1e-9 and cr(P[c],P[a],P[j])>1e-9 for j in idx if j not in(a,b,c)): continue
            T.append((a,b,c)); idx.pop(i); ok=True; break
        if not ok: break
    if len(idx)==3: T.append(tuple(idx))
    return T
def ext(M,poly,O,U,V,W,h,m,b=1.,r=None,seg=4,capm=None,both=True,bs=2):
    """polygon in the (U,V) plane at O, h along W, edges rounded by b, corners by r"""
    O,U,V,W=[np.array(q,float) for q in(O,U,V,W)]; r=b*1.05 if r is None else max(r,b*1.05)
    ol=outline(poly,r,seg); n=len(ol); w3=lambda p,z: O+U*p[0]+V*p[1]+W*z; d3=lambda q:U*q[0]+V*q[1]
    # rings: bottom cap edge .. top cap edge
    rings=[]; 
    if b>0:
        for k in range(bs+1): a=math.pi/2*(1-k/bs); rings.append((b*(1-math.cos(a)),b*(1-math.sin(a)),-math.sin(a),math.cos(a)))
        for k in range(bs+1): a=math.pi/2*k/bs; rings.append((b*(1-math.cos(a)),h-b*(1-math.sin(a)),math.sin(a),math.cos(a)))
    else: rings=[(0,0,0,1),(0,h,0,1)]
    s=[0]
    for i in range(n): s.append(s[-1]+np.linalg.norm(ol[(i+1)%n][0]-ol[i][0]))
    for a,c in zip(rings,rings[1:]):
        for i in range(n):
            j=(i+1)%n; (p,pn),(q,qn)=ol[i],ol[j]
            if np.linalg.norm(p-q)<1e-6: continue
            M.quad([w3(p-pn*a[0],a[1]),w3(q-qn*a[0],a[1]),w3(q-qn*c[0],c[1]),w3(p-pn*c[0],c[1])],[d3(pn)*a[3]+W*a[2],d3(qn)*a[3]+W*a[2],d3(qn)*c[3]+W*c[2],d3(pn)*c[3]+W*c[2]],m,[(s[i],a[1]),(s[i+1],a[1]),(s[i+1],c[1]),(s[i],c[1])])
    cp=[p-pn*b for p,pn in ol]
    for t in ears(cp):
        for z,nn in ((h,W),(0,-W)): M.tri([w3(cp[k],z) for k in t],[nn]*3,m if capm is None else capm,[cp[k] for k in t])
def rect(a,b,c,d): return [(a,b),(c,b),(c,d),(a,d)]
def box(M,x0,y0,z0,x1,y1,z1,m,b=.6,r=None): ext(M,rect(x0,y0,x1,y1),(0,0,z0),X,Y,Z,z1-z0,m,b,r)
def boxx(M,x0,y0,z0,x1,y1,z1,m,b=.6,r=None): ext(M,rect(y0,z0,y1,z1),(x0,0,0),Y,Z,X,x1-x0,m,b,r)   # rounded seen along X
def boxy(M,x0,y0,z0,x1,y1,z1,m,b=.6,r=None): ext(M,rect(z0,x0,z1,x1),(0,y0,0),Z,X,Y,y1-y0,m,b,r)   # along Y
def frame(W):
    W=np.array(W,float); W/=np.linalg.norm(W); A=Z if abs(W[2])<.9 else X; U=np.cross(A,W); U/=np.linalg.norm(U); return U,np.cross(W,U),W
def cyl(M,O,W,r,h,m,b=.5,n=32,capm=None):
    U,V,W=frame(W); lathe(M,O,W,[(0,0),(r-b,0)]+[(r-b*(1-math.sin(a)),b*(1-math.cos(a))) for a in(math.pi/4,)]+[(r,b),(r,h-b),(r-b*.293,h-b*.293),(r-b,h),(0,h)],m,n,smooth=[3,2] ,capm=capm)
def lathe(M,O,W,prof,m,n=32,smooth=None,capm=None,hard=35):
    """profile [(radius, along W)], normals smoothed under `hard` degrees"""
    U,V,W=frame(W); O=np.array(O,float); P=[np.array(p,float) for p in prof]; sn=[]
    for a,c in zip(P,P[1:]):
        d=c-a; d/=np.linalg.norm(d)+1e-9; sn.append(np.array([d[1],-d[0]]))
    def nn(i,j):
        q=sn[i]
        if 0<=j<len(sn) and q@sn[j]>math.cos(math.radians(50)): q=q+sn[j]; q=q/np.linalg.norm(q)
        return q
    cs=[(math.cos(2*math.pi*k/n),math.sin(2*math.pi*k/n)) for k in range(n+1)]
    for i,(a,c) in enumerate(zip(P,P[1:])):
        na,nc=nn(i,i-1),nn(i,i+1); mm=capm if capm is not None and i==len(P)-2 else m
        for k in range(n):
            f=lambda p,k:O+(U*cs[k][0]+V*cs[k][1])*p[0]+W*p[1]
            g=lambda q,k:(U*cs[k][0]+V*cs[k][1])*q[0]+W*q[1]
            M.quad([f(a,k),f(a,k+1),f(c,k+1),f(c,k)],[g(na,k),g(na,k+1),g(nc,k+1),g(nc,k)],mm,[(k/n*2*math.pi*max(a[0],c[0]),a[1]),((k+1)/n*2*math.pi*max(a[0],c[0]),a[1]),((k+1)/n*2*math.pi*max(a[0],c[0]),c[1]),(k/n*2*math.pi*max(a[0],c[0]),c[1])])
def bolt(M,O,W,r=2,h=1.6,m=STEEL):
    U,V,W=frame(W); cyl(M,O,W,r*1.45,.5,m,.15,20); ext(M,[(r*math.cos(a),r*math.sin(a)) for a in np.arange(6)*math.pi/3],np.array(O,float)+W*.5,U,V,W,h,m,.35,None,1)
def pipe(M,pts,r,m,bend=6,n=16,seg=7):
    P=[np.array(p,float) for p in pts]; path=[P[0]]
    for a,b,c in zip(P,P[1:],P[2:]):
        d0=(a-b)/np.linalg.norm(a-b); d1=(c-b)/np.linalg.norm(c-b); t=min(bend,.45*np.linalg.norm(a-b),.45*np.linalg.norm(c-b))
        for k in range(seg+1): q=k/seg; path.append((1-q)**2*(b+d0*t)+2*q*(1-q)*b+q*q*(b+d1*t))
    path.append(P[-1]); T=[path[1]-path[0]]+[path[i+1]-path[i-1] for i in range(1,len(path)-1)]+[path[-1]-path[-2]]; T=[t/np.linalg.norm(t) for t in T]
    U,V,_=frame(T[0]); rings=[]
    for p,t in zip(path,T):
        U=U-t*(U@t); U/=np.linalg.norm(U); V=np.cross(t,U); rings.append([(p+(U*math.cos(a)+V*math.sin(a))*r,U*math.cos(a)+V*math.sin(a)) for a in np.linspace(0,2*math.pi,n+1)])
    for A,B in zip(rings,rings[1:]):
        for k in range(n): M.quad([A[k][0],A[k+1][0],B[k+1][0],B[k][0]],[A[k][1],A[k+1][1],B[k+1][1],B[k][1]],m)
def shift(M,f):  # mirror helper: x -> -x
    o=Mesh(); a=np.array(f.t); a[:,[0,3,6,9,12,15]]*=-1; o.t=list(a); M.t+=o.t

HF,HH=32.,88.   # hinge face / height: as in the mod
def arm(M,length=330):
    L=length; T,H=3,6
    q=lambda a,b:M.quad([a,a+Y*L,b+Y*L,b],[X]*4,HOLO,[(0,0),(L/100,0),(L/100,1),(0,1)])
    c=lambda x,z:np.array([x,HF,HH+z],float)
    q(c(T,-H),c(T,H)); q(c(-T,-H),c(-T,H)); q(c(-T,H),c(T,H)); q(c(-T,-H),c(T,-H))
def emitter_slot(M,rim=STEEL,w=6,h=8.5):
    """the slot the hologram leaves by: rim, dark glass, thin light line; face at HF"""
    ext(M,rect(HH-h-2.6,-w-2.6,HH+h+2.6,w+2.6),(0,HF-3,0),Z,X,Y,2.2,rim,.6,2.2)
    ext(M,rect(HH-h-.9,-w-.9,HH+h+.9,w+.9),(0,HF-2.9,0),Z,X,Y,2.35,LIGHT,.1,1.4)
    ext(M,rect(HH-h,-w,HH+h,w),(0,HF-2.8,0),Z,X,Y,2.6,GLASS,.2,1)

def current(M):
    box(M,-32,-32,0,32,32,4,STEEL,.1)
    for x in(-26,26):
        for y in(-26,26): box(M,x-2.2,y-2.2,4,x+2.2,y+2.2,6.5,STEEL,.8)
    box(M,-22,-22,4,22,22,102,PAINT,2.5,3)
    for s in(-1,1):
        for k in range(6): z=22+k*5; boxx(M,s*22-.15,-12,z,s*22+.15,12,z+2.4,RUB,.1,1)
    box(M,-21.5,-21.5,102,21.5,21.5,108,LIGHT,.1); box(M,-24,-24,108,24,24,116,STEEL,1.5)
    box(M,-11,22,75,11,32,101,STEEL,.2); box(M,-6,31.5,80,6,32.6,96,STEEL,.1)

def variant_a(M):
    # CABINET: gate operator housing
    box(M,-33,-32,0,33,32,3.5,STEEL,.8,4)
    for x in(-27.5,27.5):
        for y in(-26.5,26.5): bolt(M,(x,y,3.5),Z,2.1)
    box(M,-22,-25,3.5,22,24,11,DARK,1.,3)
    box(M,-22.6,-25.6,11,22.6,24.6,19,HAZ,.5,3.4)
    body=[(-24.5,19),(23.5,19),(23.5,99),(15,110),(-13,110),(-24.5,101)]
    ext(M,body,(-20,0,0),Y,Z,X,40,PAINT,2.2,3)
    # steel edge frames on both road faces
    for s in(-1,1):
        m=Mesh()
        # side: recessed service door with louvres, handle, hinges
        ext(m,rect(-19.5,25,11.5,97),(19.6,0,0),Y,Z,X,.9,DARK,.3,3)
        ext(m,rect(-18.3,26.2,10.3,95.8),(20,0,0),Y,Z,X,2.2,PAINT,.9,2.4)
        ext(m,rect(-14.5,31,6.5,57),(21.4,0,0),Y,Z,X,1.2,RUB,.2,1.6)
        for k in range(6):
            z=33.2+k*4.05; ext(m,[(21.6,z+2.9),(22.2,z+3.3),(24.6,z+.6),(24,z)],(0,-14,0),X,Z,-Y,-20,STEEL,.15,.2,2)
        for z in(66,86): # hinges
            cyl(m,(22.6,-18.8,z-4),Z,1.5,8,STEEL,.4,16)
        boxx(m,22,3.2,70,23.2,8.8,84,DARK,.5,1.6); pipe(m,[(23,6,72.5),(26.2,6,72.5),(26.2,6,81.5),(23,6,81.5)],.85,STEEL,2)
        # small rating plate
        boxx(m,22,-13,75,22.7,-2,82,STEEL,.2,.8)
        for z in(76.6,78.4,80.2): boxx(m,22.6,-11.4,z,22.8,-4 if z<80 else -7,z+.7,RUB,.05)
        # vertical status light beside the door
        ext(m,rect(14,40,19.6,97),(19.4,0,0),Y,Z,X,1.6,DARK,.5,2.4)
        ext(m,rect(15.6,41.8,18,95.2),(19.6,0,0),Y,Z,X,2.1,LIGHT,.4,1.2)
        if s<0: shift(M,m)
        else: M.t+=m.t
    # emitter head: finned steel block, arm slot
    boxy(M,-13.5,22,70,13.5,25.5,106-2,DARK,.8,3)
    for k in range(4): boxy(M,-12.5,24.6+k*1.55,71.5,12.5,25.5+k*1.55,102.5,STEEL,.2,2.5)
    emitter_slot(M)
    for x in(-10.6,10.6):
        for z in(74,100): bolt(M,(x,30,z),Y,1.2,1)
    # cap ridge and beacon
    ext(M,[(-10,110),(12.5,110),(10,113.2),(-7.5,113.2)],(-14,0,0),Y,Z,X,28,DARK,.7,1)
    cyl(M,(0,1,113),Z,8.4,2.2,STEEL,.5); cyl(M,(0,1,115),Z,6.2,7.5,LIGHT,1.2); cyl(M,(0,1,121.6),Z,7.2,2.2,DARK,.7)
    for k in range(4):
        a=math.pi/4+k*math.pi/2; c=np.array([math.cos(a)*7.1,1+math.sin(a)*7.1,0]); pipe(M,[c+Z*114.5,c+Z*122],.55,STEEL)
    # conduit up the back
    for x in(-9,-3): pipe(M,[(x,-29.5,3),(x,-29.5,62),(x,-22,62)],1.7,DARK if x<-5 else STEEL,5)
    for z in(22,46): boxy(M,-12.5,-31.4,z,.5,-24,z+3.4,STEEL,.4,1)
    ext(M,rect(26,3,92,18),(0,-26,0),Z,X,Y,2,DARK,.5,2); 
    for k in range(9): boxy(M,5,-26.8,30+k*6.6,16,-25.4,33+k*6.6,RUB if 0 else STEEL,.3,1)

def vent(m,x):
    """louvred vent let into the shell: raised frame, black behind, tilted slats cut to the opening"""
    P=[(-21.5,18.5),(4.6,18.5),(10.4,50.5),(15,62.5),(-15,62.5),(-21.5,36)]
    ext(m,P,(x,0,0),Y,Z,X,.6,RUB,.1,2.6)
    ol=outline(P,3,5); n=len(ol); w=2.; H=2.4; p3=lambda p,h:np.array([x+h,p[0],p[1]]); d3=lambda q,h=0:np.array([h,q[0],q[1]])/math.hypot(1,h)
    ring=[(0,0,1,0),(0,H-.7,1,0),(.2,H-.2,.7,1),(.7,H,0,1),(w-.5,H,0,1),(w-.1,H-.2,-.7,1),(w,H-.6,-1,0),(w,.5,-1,0)]
    for a,c in zip(ring,ring[1:]):
        for i in range(n):
            (p,pn),(q,qn)=ol[i],ol[(i+1)%n]
            if np.linalg.norm(p-q)<1e-6: continue
            nr=lambda v,r:np.array([r[3],v[0]*r[2],v[1]*r[2]])/math.hypot(r[2],r[3])
            m.quad([p3(p-pn*a[0],a[1]),p3(q-qn*a[0],a[1]),p3(q-qn*c[0],c[1]),p3(p-pn*c[0],c[1])],[nr(pn,a),nr(qn,a),nr(qn,c),nr(pn,c)],DARK)
    def span(z):
        ys=[p[0]+(q[0]-p[0])*(z-p[1])/(q[1]-p[1]) for p,q in zip(P,P[1:]+P[:1]) if abs(q[1]-p[1])>1e-6 and min(p[1],q[1])<=z<=max(p[1],q[1])]
        return min(ys)+w-.2,max(ys)-w+.2
    N=9; z0=21.2; dz=(60.6-z0)/N
    for k in range(N):
        z=z0+k*dz; prof=[(.55,z+dz*1.02),(.8,z+dz*1.03),(1.95,z+dz*.62),(2.15,z+dz*.50),(2.1,z+dz*.36),(1.85,z+dz*.34),(.55,z+dz*.80)]
        prof=[(a,min(max(b,20.6),60.4)) for a,b in prof]
        for (a,za),(c,zc) in zip(prof,prof[1:]):
            t=np.array([c-a,zc-za]); 
            if np.linalg.norm(t)<1e-6: continue
            nn=np.array([-t[1],0,t[0]])/np.linalg.norm(t); (l0,r0),(l1,r1)=span(za),span(zc)
            m.quad([np.array([x+a,l0,za]),np.array([x+a,r0,za]),np.array([x+c,r1,zc]),np.array([x+c,l1,zc])],[nn]*4,14)

def variant_b(M):
    # BLADE: two leaning shells around a dark core with a light seam
    foot=[(-31,-20),(-22,-31),(20,-31),(31,-20),(31,22),(22,31.5),(-22,31.5),(-31,22)]
    foot=[(-31,-20),(-22,-32),(22,-32),(31,-20),(31,20),(22,31.5),(-22,31.5),(-31,20)]
    ext(M,foot,(0,0,0),X,Y,Z,5,STEEL,1.,1.5)
    ext(M,[(x*.86,y*.86) for x,y in foot],(0,0,5),X,Y,Z,6,DARK,1.8,2)
    for x,y in((-26,-19.5),(26,-19.5),(26,19.5),(-26,19.5)): pass
    for x,y in((-27.6,0),(27.6,0)): bolt(M,(x,y,5),Z,1.5,1.)
    core=[(-21,8),(16,8),(17,50),(25.5,72),(25.5,103),(12,117.5),(-6,117.5),(-11,88),(-19,40)]
    ext(M,core,(-9.5,0,0),Y,Z,X,19,DARK,1.,2)
    # light seams: along the core's rim, either side of a dark spine
    def rim(poly,x0,x1,m,out,b=.3):
        ol=[p for p,_ in outline(poly,3,5)]; nr=[q for _,q in outline(poly,3,5)]; n=len(ol)
        for i in range(n):
            j=(i+1)%n; p,q=ol[i]+nr[i]*out,ol[j]+nr[j]*out
            if (p[1]<14 and q[1]<14): continue
            f=lambda a,x:np.array([x,a[0],a[1]]); g=lambda a:np.array([0,a[0],a[1]])
            M.quad([f(p,x0),f(q,x0),f(q,x1),f(p,x1)],[g(nr[i]),g(nr[j]),g(nr[j]),g(nr[i])],m)
    for x in(-5.4,3.4): rim(core,x,x+2,LIGHT,.35)
    # ribs across the back of the core
    for k in range(9):
        z=22+k*6.6; y=-20.0+(z-40)*.166 if z>40 else -21+(z-8)*.0625
        boxy(M,-2.6,y-1.0,z,2.6,y+1,z+3,STEEL,.4,.8)
    shell=[(-27,11),(9,11),(13,17),(16.5,48),(28.5,72),(28.5,106),(14,121.5),(-9.5,121.5),(-14.5,112),(-19,66),(-27,34)]
    for s in(-1,1):
        m=Mesh()
        ext(m,shell,(9.6,0,0),Y,Z,X,9,PAINT,2.6,3.2)
        # inset facet: dark triangle panel with a light line, steel pivot disc on the arm's axis
        vent(m,18.2)
        # lens: status ring, stepped dark barrel, glass dome with the glow deep inside
        O=(0,7,HH); L=lambda prof,mat,n=64:lathe(m,O,X,prof,mat,n)
        L([(14.2,18),(14.2,19.6),(13.7,20.1),(12.5,20.1),(12.5,19.4)],DARK); L([(12.5,19.6),(10.6,19.6)],LIGHT)
        L([(10.6,19.2),(10.6,20.2),(10.2,20.6),(9.6,20.6),(9.2,20.2)],STEEL)
        L([(9.2,20.2),(9.0,19.7),(8.7,19.7),(8.6,19.2),(8.2,19.2)],DARK)
        R=8.3; h=2.3; S=(R*R+h*h)/(2*h); L([(S*math.sin(q),19.0+h-S+S*math.cos(q)) for q in np.linspace(math.asin(R/S),0,12)],13)
        if s<0: shift(M,m)
        else: M.t+=m.t
    # emitter between the shells
    boxy(M,-9.4,22,72,9.4,29.6,104,DARK,.6,2)
    emitter_slot(M,w=5.2)
    # top bridge
    ext(M,[(-7,117),(11,117),(8.5,120),(-5.5,120)],(-9.5,0,0),Y,Z,X,19,STEEL,.6,1)

def variant_c(M):
    # PROJECTOR: concrete footing, steel column, cradled drum
    oc=lambda a,c:[(-a,-a+c),(-a+c,-a),(a-c,-a),(a,-a+c),(a,a-c),(a-c,a),(-a+c,a),(-a,a-c)]
    ext(M,oc(32,8),(0,0,0),X,Y,Z,11,CONC,1.2,1.4)
    ext(M,oc(32.3,8.1),(0,0,11),X,Y,Z,8,HAZ,.3,1)
    ext(M,oc(32,8),(0,0,19),X,Y,Z,3,CONC,1.2,1.4)
    ext(M,oc(20,6),(0,0,22),X,Y,Z,2.4,STEEL,.6,1.4)
    for x in(-15,15):
        for y in(-15,15): bolt(M,(x,y,24.4),Z,1.9)
    # column with gussets, collar
    cyl(M,(0,0,24),Z,10,36,DARK,.5,40)
    for k in range(4):
        a=k*math.pi/2; d=np.array([math.cos(a),math.sin(a),0]); e=np.cross(Z,d)
        ext(M,[(9,24.4),(18.2,24.4),(18.2,26.4),(10.2,42),(9,42)],-e*1.1,d,Z,-e,-2.2,DARK,.4,.6)
    lathe(M,(0,0,0),Z,[(10,46),(11.7,46.6),(11.7,50.4),(10,51)],STEEL,40); 
    lathe(M,(0,0,0),Z,[(10,52.6),(11.2,52.8),(11.2,55),(10,55.2)],LIGHT,40)
    lathe(M,(0,0,0),Z,[(10,56),(15,60),(15,63.4),(0,63.4)],STEEL,40)
    # cradle: U in the XZ plane, two cheeks
    ch=[(-24.6,62.5),(24.6,62.5),(24.6,HH+7),(20.6,HH+9),(20.6,72),(13,65.6),(-13,65.6),(-20.6,72),(-20.6,HH+9),(-24.6,HH+7)]
    ext(M,[(x,z) for x,z in ch],(0,8,0),X,Z,-Y,16,SEC,1.1,1.6)
    # drum along Y
    D=lambda prof,m,n=56:lathe(M,(0,0,HH),Y,prof,m,n)
    D([(0,-28),(13,-28),(15.5,-26.5),(17,-23),(17,-21)],DARK); 
    D([(17,-21.5),(18.8,-20.8),(19.4,-19.5),(19.4,-9.6),(18.8,-9)],PAINT)
    for k in range(5): D([(16,-9+k*3.7),(19,-8.7+k*3.7),(19,-7.1+k*3.7),(16,-6.8+k*3.7)],STEEL)
    D([(16.4,-9.5),(16.4,9.6)],RUB)
    D([(18.8,9.4),(19.4,10),(19.4,22),(18.6,23.2),(17.6,23.2)],PAINT)
    D([(17.6,23.2),(17.6,24.9)],LIGHT); D([(17.4,24.9),(19,25.2),(19,28.4),(18,29.4),(15,29.4),(13.8,28.2),(0,28.2)],STEEL)
    D([(13.4,28.25),(13.4,28.8),(12.4,28.8),(12.4,28.25)],DARK)
    for k in range(8):
        a=k*math.pi/4+math.pi/8; bolt(M,(16.6*math.cos(a),29.3,HH+16.6*math.sin(a)),Y,.8,.6)
    emitter_slot(M,rim=DARK,w=5,h=8)
    # pivots on the cheeks, status eye on both road sides
    for s in(-1,1):
        cyl(M,(s*24.2,0,HH),X*s,7.6,2.2,DARK,.6,40); cyl(M,(s*26.2,0,HH),X*s,5.4,.7,LIGHT,.2,40); cyl(M,(s*26.3,0,HH),X*s,3.6,1.6,STEEL,.5,6)
    # rear vent and cable into the footing
    for r in(4,7,10): D([(r,-28.1),(r+.2,-28.9),(r+1.4,-28.9),(r+1.6,-28.1)],STEEL)
    pipe(M,[(0,-27,82),(0,-36.5,80),(0,-33,40),(0,-25,34),(0,-22,23)],1.9,RUB,12,16,10); cyl(M,(0,-27.5,82),-Y+Z*-.1,3,3,STEEL,.5,24); cyl(M,(0,-22,21.5),Z,3.2,3.5,STEEL,.5,24)
    # carrying handle / guard rail on top
    pipe(M,[(0,-15,HH+18.5),(0,-15,HH+25),(0,16,HH+25),(0,16,HH+18.5)],1.3,STEEL,5)
    for y in(-15,16): cyl(M,(0,y,HH+18.6),Z,2.4,1.6,DARK,.4,20)

def ground(M,y0=-45,far=2400):
    def flat(a,b,c,d,z,m): M.quad([(a,b,z),(c,b,z),(c,d,z),(a,d,z)],[Z]*4,m)
    flat(-far,y0,far,860,0,ASPH); M.quad([(-far,y0,0),(far,y0,0),(far,y0,-40),(-far,y0,-40)],[-Y]*4,CONC)
    flat(-far,-900,far,y0+1,-40,CONC); flat(-90000,-90000,90000,90000,-60,GRASS); flat(-far,42,far,52,.15,LINE); flat(-far,780,far,790,.15,LINE)
