#include "Buildables/RMBarrierModel.h"
#include <cstdio>
int main(int c,char**a){FRMMesh S,B,T;RMBarrierModel::Build(S,B,T,RMBarrierModel::EDetail(c>2?a[2][0]-'0':0));FILE*f=fopen(a[1],"wb");int bad=0;
 auto dump=[&](FRMMesh&M,int fixed){for(int i=0;i<M.Triangles.Num();i+=3){float o[25];FVector n;for(int k=0;k<3;k++){int q=M.Triangles[i+k];FVector p=M.Vertices[q];n=M.Normals[q];if(std::abs(n.SizeSquared()-1)>.01||!(p.SizeSquared()<1e6))bad++;float w[6]={(float)p.X,(float)p.Y,(float)p.Z,(float)n.X,(float)n.Y,(float)n.Z};for(int j=0;j<3;j++){o[k*3+j]=w[j];o[9+k*3+j]=w[3+j];}o[18+k*2]=o[19+k*2]=0;}
   static const int mp[5]={2,14,11,3,13};o[24]=fixed>=0?fixed:mp[(int)M.UVs[M.Triangles[i]].X];fwrite(o,4,25,f);}};
 dump(S,0);dump(B,1);dump(T,-1);fclose(f);double zx=0,yx=-99,ym=99,xx=0;for(auto*M:{&S,&B,&T})for(auto&p:M->Vertices){zx=std::max(zx,p.Z);yx=std::max(yx,p.Y);ym=std::min(ym,p.Y);xx=std::max(xx,p.X);}
 printf("tris %d %d %d = %d verts %d bad %d uv1 %d/%d box x%.1f y%.1f..%.1f z%.1f\n",S.Triangles.Num()/3,B.Triangles.Num()/3,T.Triangles.Num()/3,(S.Triangles.Num()+B.Triangles.Num()+T.Triangles.Num())/3,S.Vertices.Num()+B.Vertices.Num()+T.Vertices.Num(),bad,T.MarkUV1.Num(),T.Vertices.Num(),xx,ym,yx,zx);}
