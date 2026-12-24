#pragma once
#include "CoreMinimal.h"
struct FRMMesh{TArray<FVector>Vertices;TArray<int32>Triangles;TArray<FVector>Normals;TArray<FVector2D>UVs;TArray<FVector2D>MarkUV1;
int32 AddVertex(const FVector&P,const FVector&N,const FVector2D&UV,const FVector&T){Normals.Add(N);UVs.Add(UV);return Vertices.Add(P);}
void AddTriangle(int32 A,int32 B,int32 C,const FVector&D){FVector g=FVector::CrossProduct(Vertices[B]-Vertices[A],Vertices[C]-Vertices[A]);bool s=FVector::DotProduct(g,D)<0;Triangles.Add(A);Triangles.Add(s?C:B);Triangles.Add(s?B:C);}
void AddQuad(const FVector&a,const FVector&b,const FVector&c,const FVector&d,const FVector&N,const FVector2D&u,const FVector2D&,const FVector2D&,const FVector2D&){int32 i=AddVertex(a,N,u,N);AddVertex(b,N,u,N);AddVertex(c,N,u,N);AddVertex(d,N,u,N);AddTriangle(i,i+1,i+2,N);AddTriangle(i,i+2,i+3,N);}
void AddBox(const FVector&C,const FVector&x,const FVector&y,const FVector&z,const FVector&h,float){FVector A[3]={x*h.X,y*h.Y,z*h.Z},n[3]={x,y,z};for(int i=0;i<3;i++)for(int s=-1;s<=1;s+=2){FVector f=C+A[i]*s,u=A[(i+1)%3],v=A[(i+2)%3];FVector2D q(0,0);AddQuad(f-u-v,f+u-v,f+u+v,f-u+v,n[i]*s,q,q,q,q);}}};
namespace RMGeometry{inline void MapToPoleChrome(FRMMesh&,int32=0){}}
