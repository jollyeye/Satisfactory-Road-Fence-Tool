// tiny path tracer: ./pt scene.bin out.bin W H spp cx cy cz tx ty tz fov lr lg lb threads
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <pthread.h>
#include <stdint.h>
typedef struct{float x,y,z;}V;
static inline V v(float x,float y,float z){V a={x,y,z};return a;}
static inline V add(V a,V b){return v(a.x+b.x,a.y+b.y,a.z+b.z);}
static inline V sub(V a,V b){return v(a.x-b.x,a.y-b.y,a.z-b.z);}
static inline V mul(V a,float s){return v(a.x*s,a.y*s,a.z*s);}
static inline V had(V a,V b){return v(a.x*b.x,a.y*b.y,a.z*b.z);}
static inline float dot(V a,V b){return a.x*b.x+a.y*b.y+a.z*b.z;}
static inline V cross(V a,V b){return v(a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x);}
static inline V norm(V a){return mul(a,1.f/sqrtf(dot(a,a)+1e-20f));}
typedef struct{V p[3],n[3];float uv[6];float mat;}T; // 25 floats
typedef struct{V lo,hi;int l,r,s,c;}N;
static T*tr;static int nt;static int*ix;static N*nd;static int nn;static V*cen;
static float ax(V a,int k){return k==0?a.x:k==1?a.y:a.z;}
static V vmin(V a,V b){return v(fminf(a.x,b.x),fminf(a.y,b.y),fminf(a.z,b.z));}
static V vmax(V a,V b){return v(fmaxf(a.x,b.x),fmaxf(a.y,b.y),fmaxf(a.z,b.z));}
static float area(V lo,V hi){V d=sub(hi,lo);return d.x*d.y+d.y*d.z+d.z*d.x;}
static int build(int s,int c){
  int id=nn++;N n;n.lo=v(1e9,1e9,1e9);n.hi=v(-1e9,-1e9,-1e9);V cl=n.lo,ch=n.hi;
  for(int i=s;i<s+c;i++){T*t=&tr[ix[i]];for(int k=0;k<3;k++){n.lo=vmin(n.lo,t->p[k]);n.hi=vmax(n.hi,t->p[k]);}cl=vmin(cl,cen[ix[i]]);ch=vmax(ch,cen[ix[i]]);}
  n.s=s;n.c=c;n.l=n.r=-1;
  if(c>3){float best=1e30f;int bk=-1,bb=0;
    for(int k=0;k<3;k++){float lo=ax(cl,k),w=ax(ch,k)-lo;if(w<1e-5f)continue;
      int cnt[12]={0};V blo[12],bhi[12];for(int b=0;b<12;b++){blo[b]=v(1e9,1e9,1e9);bhi[b]=v(-1e9,-1e9,-1e9);}
      for(int i=s;i<s+c;i++){int b=(ax(cen[ix[i]],k)-lo)/w*11.999f;cnt[b]++;for(int q=0;q<3;q++){blo[b]=vmin(blo[b],tr[ix[i]].p[q]);bhi[b]=vmax(bhi[b],tr[ix[i]].p[q]);}}
      for(int b=1;b<12;b++){int a=0,d=0;V l1=v(1e9,1e9,1e9),h1=v(-1e9,-1e9,-1e9),l2=l1,h2=h1;
        for(int q=0;q<b;q++){a+=cnt[q];l1=vmin(l1,blo[q]);h1=vmax(h1,bhi[q]);}for(int q=b;q<12;q++){d+=cnt[q];l2=vmin(l2,blo[q]);h2=vmax(h2,bhi[q]);}
        if(!a||!d)continue;float co=a*area(l1,h1)+d*area(l2,h2);if(co<best){best=co;bk=k;bb=b;}}}
    if(bk>=0){float lo=ax(cl,bk),w=ax(ch,bk)-lo;int i=s,j=s+c-1;while(i<=j){int b=(ax(cen[ix[i]],bk)-lo)/w*11.999f;if(b<bb)i++;else{int q=ix[i];ix[i]=ix[j];ix[j--]=q;}}
      if(i>s&&i<s+c){n.l=build(s,i-s);n.r=build(i,s+c-i);}}}
  nd[id]=n;return id;}
static inline float boxhit(const N*n,V o,V id,float tm){
  float a=(n->lo.x-o.x)*id.x,b=(n->hi.x-o.x)*id.x,t0=fminf(a,b),t1=fmaxf(a,b);
  a=(n->lo.y-o.y)*id.y;b=(n->hi.y-o.y)*id.y;t0=fmaxf(t0,fminf(a,b));t1=fminf(t1,fmaxf(a,b));
  a=(n->lo.z-o.z)*id.z;b=(n->hi.z-o.z)*id.z;t0=fmaxf(t0,fminf(a,b));t1=fminf(t1,fmaxf(a,b));
  return (t1>=fmaxf(t0,0)&&t0<tm)?fmaxf(t0,0):1e30f;}
static int hit(V o,V d,float*tm,float*bu,float*bv,int shadow){
  V id=v(1/(fabsf(d.x)<1e-9f?1e-9f:d.x),1/(fabsf(d.y)<1e-9f?1e-9f:d.y),1/(fabsf(d.z)<1e-9f?1e-9f:d.z));
  int st[64],sp=0,h=-1;st[sp++]=0;
  while(sp){N*n=&nd[st[--sp]];if(boxhit(n,o,id,*tm)>1e29f)continue;
    if(n->l<0){for(int i=n->s;i<n->s+n->c;i++){T*t=&tr[ix[i]];if(shadow&&t->mat==4)continue;V e1=sub(t->p[1],t->p[0]),e2=sub(t->p[2],t->p[0]),pv=cross(d,e2);float de=dot(e1,pv);if(fabsf(de)<1e-9f)continue;de=1/de;
        V tv=sub(o,t->p[0]);float u=dot(tv,pv)*de;if(u<0||u>1)continue;V q=cross(tv,e1);float w=dot(d,q)*de;if(w<0||u+w>1)continue;float tt=dot(e2,q)*de;if(tt>1e-3f&&tt<*tm){*tm=tt;*bu=u;*bv=w;h=ix[i];if(shadow)return h;}}}
    else{float a=boxhit(&nd[n->l],o,id,*tm),b=boxhit(&nd[n->r],o,id,*tm);if(a<b){if(b<1e29f)st[sp++]=n->r;st[sp++]=n->l;}else{if(a<1e29f)st[sp++]=n->l;if(b<1e29f)st[sp++]=n->r;}}}
  return h;}
static inline float rnd(uint32_t*s){*s^=*s<<13;*s^=*s>>17;*s^=*s<<5;return (*s>>8)*(1.f/16777216.f);}
static float h3(int x,int y,int z){uint32_t h=x*374761393u+y*668265263u+z*2147483647u;h=(h^(h>>13))*1274126177u;return ((h^(h>>16))&0xffff)/65535.f;}
static float noise(V p){int X=floorf(p.x),Y=floorf(p.y),Z=floorf(p.z);float fx=p.x-X,fy=p.y-Y,fz=p.z-Z;fx=fx*fx*(3-2*fx);fy=fy*fy*(3-2*fy);fz=fz*fz*(3-2*fz);float r=0;for(int i=0;i<8;i++)r+=h3(X+(i&1),Y+(i>>1&1),Z+(i>>2))*((i&1)?fx:1-fx)*((i>>1&1)?fy:1-fy)*((i>>2)?fz:1-fz);return r;}
static V SUN;static V LC,LN,PC={.91f,.32f,.06f};
static V sky(V d){float z=fmaxf(d.z,0);float t=powf(1-z,3.f);V c=add(mul(v(.16f,.30f,.58f),1-t),mul(v(.78f,.80f,.80f),t));
  float s=fmaxf(dot(d,SUN),0);c=add(c,mul(v(1.f,.75f,.45f),.6f*powf(s,24)));
  if(d.z<0){c=v(.23f,.24f,.22f);}
  // soft cloud bands, something for the metal to reflect
  if(d.z>0.02f){float n=noise(v(d.x/(d.z+.25f)*1.6f+7,d.y/(d.z+.25f)*1.6f+3,1))*.65f+noise(v(d.x/(d.z+.25f)*4,d.y/(d.z+.25f)*4,9))*.35f;n=fminf(fmaxf((n-.48f)*4,0),1);c=add(mul(c,1-.6f*n),mul(v(1.05f,1.03f,1.f),.6f*n));}
  else if(d.z>-.03f)c=v(.30f,.34f,.30f);
  return c;}
static int W,H,SPP,NTH;static V C,F,R,U;static float TF;static float*out;static volatile int row=0;static pthread_mutex_t mx=PTHREAD_MUTEX_INITIALIZER;
static V onb(V n,V l){V a=fabsf(n.z)<.99f?v(0,0,1):v(1,0,0);V t=norm(cross(a,n)),b=cross(n,t);return add(add(mul(t,l.x),mul(b,l.y)),mul(n,l.z));}
typedef struct{V al;float rough,metal,coat;V em;float a;}M;
static M shade(int m,V p,float u,float w){M o;memset(&o,0,sizeof o);o.a=1;o.rough=.6f;
  float n1=noise(mul(p,.12f)),n2=noise(mul(p,.9f)),n3=noise(mul(p,4.f));
  switch(m){
  case 0:o.al=mul(v(.60f,.62f,.63f),.85f+.2f*n1);o.metal=1;o.rough=.27f+.14f*n2;break;               // steel
  case 1:o.al=mul(PC,.90f+.12f*n1);o.rough=.35f;o.coat=1;break;                        // primary paint
  case 2:o.al=mul(v(.050f,.053f,.060f),.85f+.3f*n1);o.rough=.42f+.1f*n2;o.coat=.6f;break;              // dark paint
  case 3:o.em=mul(LC,1.f);o.al=v(0,0,0);break;                                                           // status light
  case 4:{float s=u-floorf(u);float red=s<.5f?1:0;float e=fminf(w,1-w);float g=e<.1f?1.f:0.f;V c=red?v(1.f,.035f,.02f):v(.92f,.93f,1.f);o.em=mul(c,red?(3.6f+4.f*g):(1.9f+2.2f*g));o.a=.50f+.25f*g;break;}
  case 5:{float s=(u+w)/11.f;s-=floorf(s);o.al=s<.5f?v(.86f,.55f,.03f):v(.03f,.03f,.03f);o.rough=.45f;o.coat=.6f;break;} // hazard
  case 6:o.al=mul(v(.070f,.072f,.078f),.7f+.35f*n3+.25f*n1);o.rough=.85f;break;                        // asphalt
  case 7:o.al=mul(v(.40f,.39f,.37f),.75f+.18f*n1+.12f*n2+.1f*n3);o.rough=.85f;break;                   // concrete
  case 8:o.al=mul(v(.75f,.75f,.72f),.85f+.2f*n3);o.rough=.6f;break;                                    // road line
  case 9:o.al=v(.012f,.013f,.016f);o.rough=.08f;o.coat=1;break;                                         // glass
  case 10:o.al=mul(v(.30f,.31f,.33f),.9f+.15f*n1);o.rough=.40f;o.coat=.7f;break;                       // secondary paint, grey
  case 11:o.al=v(.022f,.022f,.024f);o.rough=.75f;break;                                                 // rubber
  case 13:o.al=v(.006f,.006f,.007f);o.rough=.05f;o.coat=1;break;
  case 14:o.al=mul(v(.27f,.28f,.30f),.9f+.15f*n1);o.metal=1;o.rough=.36f+.1f*n2;break;
  default:o.al=mul(v(.10f,.13f,.055f),.6f+.5f*n1);o.rough=.9f;}
  return o;}
static V trace(V o,V d,uint32_t*s,V*AL,V*NO,float*DE){V L=v(0,0,0),th=v(1,1,1);int spec=1;int bounce=0;*AL=v(1,1,1);*NO=v(0,0,0);*DE=1e4;int first=1;
  for(int it=0;it<14&&bounce<5;it++){float t=1e30f,bu,bw;int h=hit(o,d,&t,&bu,&bw,0);
    if(h<0){V c=sky(d);L=add(L,had(th,c));break;}
    T*q=&tr[h];float b0=1-bu-bw;V p=add(o,mul(d,t));V ng=norm(cross(sub(q->p[1],q->p[0]),sub(q->p[2],q->p[0])));
    V n=norm(add(add(mul(q->n[0],b0),mul(q->n[1],bu)),mul(q->n[2],bw)));if(dot(ng,n)<0)ng=mul(ng,-1);if(dot(ng,d)>0){ng=mul(ng,-1);n=mul(n,-1);}
    if(dot(n,d)>-0.02f)n=norm(add(n,mul(ng,.3f)));
    float uu=q->uv[0]*b0+q->uv[2]*bu+q->uv[4]*bw,ww=q->uv[1]*b0+q->uv[3]*bu+q->uv[5]*bw;M m=shade((int)q->mat,p,uu,ww);
    if((int)q->mat==4){ if(spec)L=add(L,had(th,mul(m.em,m.a)));th=mul(th,1-m.a*.75f);o=add(p,mul(d,2e-2f));continue;}
    if((int)q->mat==3){if(first){*AL=v(1,1,1);*NO=n;*DE=t;}L=add(L,had(th,mul(m.em,spec?3.6f:3.f)));break;}
    if(first&&t>900){float fg=1-expf(-(t-900)/9000.f);L=add(L,mul(v(.62f,.68f,.74f),fg));th=mul(th,1-fg);}
    if((int)q->mat==13&&spec){float ci=-dot(n,d),et=1/1.5f,k2=1-et*et*(1-ci*ci);V rf=norm(add(mul(d,et),mul(n,et*ci-sqrtf(k2))));float sx=rf.x<0?1:-1;float dep=5.5f;float tt=dep/fmaxf(fabsf(rf.x),.2f);float ly=p.y+rf.y*tt-7,lz=p.z+rf.z*tt-88;float r=sqrtf(ly*ly+lz*lz);
      V hot=add(mul(LN,.55f),v(.55f,.42f,.22f));V e=add(mul(hot,7.f*expf(-r*r/.9f)),add(mul(LN,3.2f*expf(-r*r/5.f)),mul(LN,.24f*expf(-r*r/24.f))));
      float rg=0;const float R0[4]={3.3f,4.7f,6.0f,7.2f};for(int i=0;i<4;i++){float dd=(r-R0[i])/.13f;rg+=expf(-dd*dd)*(.5f-.09f*i);}e=add(e,mul(add(mul(LN,.8f),v(.05f,.05f,.06f)),rg*.8f));if(r>8.2f)e=v(0,0,0);L=add(L,had(th,mul(e,1-(.04f+.96f*powf(1-fmaxf(ci,0),5)))));(void)sx;}
    if(first){*NO=n;*DE=t;*AL=m.metal>0?v(1,1,1):add(m.al,v(.04f,.04f,.04f));first=0;}
    p=add(p,mul(ng,2e-2f));float c=fminf(fmaxf(-dot(n,d),0),1);float fr=.04f+.96f*powf(1-c,5);
    float ps=m.metal>0?1:(m.coat>0?fr*m.coat:fr*(1-m.rough)*.7f);
    // sun
    {V sd=norm(add(SUN,mul(v(rnd(s)-.5f,rnd(s)-.5f,rnd(s)-.5f),.05f)));float nl=dot(n,sd);if(nl>0&&dot(ng,sd)>0){float tt=1e30f,a,b;if(hit(p,sd,&tt,&a,&b,1)<0){V sc=v(4.6f,4.0f,3.2f);V hv=norm(sub(sd,d));float al=m.rough*m.rough,a2=al*al,nh=fmaxf(dot(n,hv),0),dd=nh*nh*(a2-1)+1;float D=a2/(3.14159f*dd*dd);float sp=fminf(D*.25f,6.f);V f0=m.metal>0?m.al:v(.04f*(m.coat>0?m.coat:.3f),.04f*(m.coat>0?m.coat:.3f),.04f*(m.coat>0?m.coat:.3f));
        V br=add(mul(m.al,(m.metal>0?0:1)*(1-ps)),mul(f0,sp));V ad=had(had(th,br),mul(sc,nl));if(bounce>0){ad.x=fminf(ad.x,2);ad.y=fminf(ad.y,2);ad.z=fminf(ad.z,2);}L=add(L,ad);}}}
    if(rnd(s)<ps){V r=sub(d,mul(n,2*dot(d,n)));float a=m.rough*m.rough;float z=rnd(s)*2-1,ph=6.28318f*rnd(s),rr=sqrtf(1-z*z),rad=cbrtf(rnd(s));V j=mul(v(rr*cosf(ph),rr*sinf(ph),z),a*rad*1.2f);d=norm(add(r,j));if(dot(d,ng)<=0)d=norm(sub(d,mul(ng,2*dot(d,ng))));if(m.metal>0)th=had(th,m.al);spec=1;}
    else{float r1=rnd(s),r2=6.28318f*rnd(s),r=sqrtf(r1);d=onb(n,v(r*cosf(r2),r*sinf(r2),sqrtf(1-r1)));if(dot(d,ng)<=0)break;th=had(th,m.al);spec=0;}
    o=p;bounce++;if(bounce>2){float k=fmaxf(th.x,fmaxf(th.y,th.z));if(rnd(s)>k)break;th=mul(th,1/k);}
  }
  L.x=fminf(L.x,12);L.y=fminf(L.y,12);L.z=fminf(L.z,12);return L;}
static void*work(void*z){for(;;){pthread_mutex_lock(&mx);int y=row++;pthread_mutex_unlock(&mx);if(y>=H)return 0;
  for(int x=0;x<W;x++){uint32_t s=(y*W+x)*2654435761u+12345u;s^=s>>15;if(!s)s=1;for(int k=0;k<4;k++)rnd(&s);V c=v(0,0,0),A=c,Nn=c;float D=0;float m2=0;
    for(int k=0;k<SPP;k++){float fx=(x+rnd(&s))/W*2-1,fy=1-(y+rnd(&s))/H*2;V d=norm(add(F,add(mul(R,fx*TF*W/H),mul(U,fy*TF))));V a,n;float de;V L=trace(C,d,&s,&a,&n,&de);c=add(c,L);A=add(A,a);Nn=add(Nn,n);D+=de;float l=(L.x+L.y+L.z)/3;m2+=l*l;}
    float*o=out+(y*W+x)*11;float i=1.f/SPP;float l=(c.x+c.y+c.z)/3*i;o[0]=c.x*i;o[1]=c.y*i;o[2]=c.z*i;o[3]=A.x*i;o[4]=A.y*i;o[5]=A.z*i;o[6]=Nn.x*i;o[7]=Nn.y*i;o[8]=Nn.z*i;o[9]=D*i;o[10]=fmaxf(m2*i-l*l,0)*i;}}}
// feature guided a-trous, sigma from the variance of the mean
static void denoise(void){int n=W*H;float*a=malloc(n*12),*b=malloc(n*12),*va=malloc(n*4),*vb=malloc(n*4);
  for(int i=0;i<n;i++){float*o=out+i*11;for(int k=0;k<3;k++)a[i*3+k]=o[k]/fmaxf(o[3+k],.02f);float al=(o[3]+o[4]+o[5])/3;va[i]=o[10]/fmaxf(al*al,4e-4f);}
  const float ke[3]={.375f,.25f,.0625f};
  for(int it=0;it<4;it++){int st=1<<it;for(int y=0;y<H;y++)for(int x=0;x<W;x++){int i=y*W+x;float*o=out+i*11;float sw=0,sc[3]={0},sv=0;float li=(a[i*3]+a[i*3+1]+a[i*3+2])/3;
      float vv=0,vc=0;for(int q=-1;q<=1;q++)for(int p=-1;p<=1;p++){int X=x+p,Y=y+q;if(X<0||Y<0||X>=W||Y>=H)continue;vv+=va[Y*W+X];vc++;}float sig=2.2f*sqrtf(vv/vc)+1e-3f;
      for(int q=-2;q<=2;q++)for(int p=-2;p<=2;p++){int X=x+p*st,Y=y+q*st;if(X<0||Y<0||X>=W||Y>=H)continue;int j=Y*W+X;float*g=out+j*11;float dn=o[6]*g[6]+o[7]*g[7]+o[8]*g[8];float wn=powf(fmaxf(dn,0),96);if(o[9]>9e3f&&g[9]>9e3f)wn=1;float wd=expf(-fabsf(o[9]-g[9])/(.012f*o[9]*st*.5f+1e-3f));float da=fabsf(o[3]-g[3])+fabsf(o[4]-g[4])+fabsf(o[5]-g[5]);float wa=expf(-da*25);float lj=(a[j*3]+a[j*3+1]+a[j*3+2])/3;float w=ke[abs(p)]*ke[abs(q)]*wn*wd*wa*expf(-fabsf(li-lj)/sig);sw+=w;sv+=w*w*va[j];for(int k=0;k<3;k++)sc[k]+=w*a[j*3+k];}
      if(sw>1e-6f){for(int k=0;k<3;k++)b[i*3+k]=sc[k]/sw;vb[i]=sv/(sw*sw);}else{memcpy(b+i*3,a+i*3,12);vb[i]=va[i];}}
    float*t=a;a=b;b=t;t=va;va=vb;vb=t;}
  for(int i=0;i<n;i++){float*o=out+i*11;for(int k=0;k<3;k++)o[k]=a[i*3+k]*fmaxf(o[3+k],.02f);}}
int main(int c,char**g){FILE*f=fopen(g[1],"rb");fseek(f,0,2);nt=ftell(f)/sizeof(T);rewind(f);tr=malloc(nt*sizeof(T));if(fread(tr,sizeof(T),nt,f)!=nt)return 1;fclose(f);
  W=atoi(g[3]);H=atoi(g[4]);SPP=atoi(g[5]);C=v(atof(g[6]),atof(g[7]),atof(g[8]));V t=v(atof(g[9]),atof(g[10]),atof(g[11]));TF=tanf(atof(g[12])*.0087266f);LC=v(atof(g[13]),atof(g[14]),atof(g[15]));NTH=2;
  LN=c>19?v(atof(g[19]),atof(g[20]),atof(g[21])):LC;if(c>22)PC=v(atof(g[22]),atof(g[23]),atof(g[24]));SUN=norm(v(atof(g[16]),atof(g[17]),atof(g[18])));F=norm(sub(t,C));R=norm(cross(F,v(0,0,1)));U=cross(R,F);
  ix=malloc(nt*4);cen=malloc(nt*sizeof(V));nd=malloc(2*nt*sizeof(N));for(int i=0;i<nt;i++){ix[i]=i;cen[i]=mul(add(add(tr[i].p[0],tr[i].p[1]),tr[i].p[2]),1/3.f);}build(0,nt);
  out=malloc((size_t)W*H*44);pthread_t th[8];for(int i=0;i<NTH;i++)pthread_create(&th[i],0,work,0);for(int i=0;i<NTH;i++)pthread_join(th[i],0);denoise();
  f=fopen(g[2],"wb");for(int i=0;i<W*H;i++)fwrite(out+i*11,4,3,f);fclose(f);fprintf(stderr,"%d tris\n",nt);return 0;}
