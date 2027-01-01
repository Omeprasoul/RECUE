#include "fft_radix2.h"
extern double acos(double);
extern double cos(double);
extern double sin(double);
int rcu20_hann(size_t n,float* out){
 if(!out||n<2)return 0;
 double twopi=2.0*acos(-1.0);
 for(size_t i=0;i<n;i++)out[i]=(float)((1.0-cos((-twopi*(double)i)/(double)(n-1)))*0.5);
 return 1;
}
int rcu20_reference_fft(float* z,size_t n){
 if(!z||n<2||(n&(n-1))||n>65536)return 0;
 for(size_t i=1,j=0;i<n;i++){
  size_t bit=n>>1;for(;j&bit;bit>>=1)j^=bit;j^=bit;
  if(i<j){float r=z[2*i],m=z[2*i+1];z[2*i]=z[2*j];z[2*i+1]=z[2*j+1];z[2*j]=r;z[2*j+1]=m;}
 }
 double twopi=2*acos(-1.0);
 for(size_t len=2;len<=n;len<<=1){
  for(size_t k=0;k<n;k+=len)for(size_t j=0;j<len/2;j++){
   double phase=-twopi*(double)j/(double)len;
   float wr=(float)cos(phase),wi=(float)sin(phase);
   size_t a=k+j,b=a+len/2;
   float br=z[2*b],bi=z[2*b+1],tr=wr*br-wi*bi,ti=wr*bi+wi*br;
   float ar=z[2*a],ai=z[2*a+1];
   z[2*a]=ar+tr;z[2*a+1]=ai+ti;z[2*b]=ar-tr;z[2*b+1]=ai-ti;
  }
 }
 return 1;
}
