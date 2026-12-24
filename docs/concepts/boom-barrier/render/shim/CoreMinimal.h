#pragma once
#include <vector>
#include <cmath>
#include <cstdint>
#include <algorithm>
#include <initializer_list>
using int32=int32_t; using uint8=uint8_t;
#define PI (3.1415926535897932f)
struct FVector2D{double X=0,Y=0;FVector2D(){}FVector2D(double x,double y):X(x),Y(y){}FVector2D operator+(FVector2D b)const{return{X+b.X,Y+b.Y};}FVector2D operator-(FVector2D b)const{return{X-b.X,Y-b.Y};}FVector2D operator*(double s)const{return{X*s,Y*s};}FVector2D operator/(double s)const{return{X/s,Y/s};}double Size()const{return std::sqrt(X*X+Y*Y);}FVector2D GetSafeNormal()const{double s=Size();return s>0?*this/s:FVector2D();}};
struct FVector{double X=0,Y=0,Z=0;FVector(){}FVector(double x,double y,double z):X(x),Y(y),Z(z){}FVector operator+(FVector b)const{return{X+b.X,Y+b.Y,Z+b.Z};}FVector operator-(FVector b)const{return{X-b.X,Y-b.Y,Z-b.Z};}FVector operator-()const{return{-X,-Y,-Z};}FVector operator*(double s)const{return{X*s,Y*s,Z*s};}double SizeSquared()const{return X*X+Y*Y+Z*Z;}FVector GetSafeNormal()const{double s=std::sqrt(SizeSquared());return s>1e-9?*this*(1/s):FVector();}
static const FVector ForwardVector,RightVector,UpVector,ZeroVector;static double DotProduct(FVector a,FVector b){return a.X*b.X+a.Y*b.Y+a.Z*b.Z;}static FVector CrossProduct(FVector a,FVector b){return{a.Y*b.Z-a.Z*b.Y,a.Z*b.X-a.X*b.Z,a.X*b.Y-a.Y*b.X};}};
inline const FVector FVector::ForwardVector{1,0,0},FVector::RightVector{0,1,0},FVector::UpVector{0,0,1},FVector::ZeroVector{0,0,0};
template<class T>struct TArray{std::vector<T>v;TArray(){}TArray(std::initializer_list<T>l):v(l){}int32 Num()const{return(int32)v.size();}int32 Add(const T&t){v.push_back(t);return Num()-1;}T&operator[](int32 i){return v.at(i);}const T&operator[](int32 i)const{return v.at(i);}void RemoveAt(int32 i){v.erase(v.begin()+i);}void SetNumZeroed(int32 n){v.resize(n);}auto begin(){return v.begin();}auto end(){return v.end();}auto begin()const{return v.begin();}auto end()const{return v.end();}};
struct FMath{static double Sin(double a){return std::sin(a);}static double Cos(double a){return std::cos(a);}static double Tan(double a){return std::tan(a);}static double Asin(double a){return std::asin(a);}static double Atan2(double a,double b){return std::atan2(a,b);}template<class T>static T Abs(T a){return std::abs(a);}template<class T>static T Max(T a,T b){return a>b?a:b;}template<class T>static T Min(T a,T b){return a<b?a:b;}template<class T>static T Clamp(T a,T b,T c){return a<b?b:a>c?c:a;}};
