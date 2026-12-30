#pragma once
#include <algorithm>
#include <cmath>
#include <complex>
#include <vector>
struct Chain { float eq[8]{}, ratio=1, threshold=-24, delay=0, delayMix=0, decay=.8f, reverbMix=0; };
struct Stats { float spec[8]{}, spread=18, level=-24, delay=0, delayMix=0, decay=.8f; bool ok=false; };
static const float BANDS[8]={100,200,400,800,1600,3200,6400,12000};
static const double PI=3.14159265358979;
inline float pct(std::vector<float> v,float p){ if(v.empty())return 0; std::sort(v.begin(),v.end()); return v[size_t(p*(v.size()-1))]; }
inline void fft(std::vector<std::complex<float>>& a){ size_t n=a.size(); for(size_t i=1,j=0;i<n;i++){ size_t b=n>>1; for(;j&b;b>>=1)j^=b; j^=b; if(i<j)std::swap(a[i],a[j]); }
  for(size_t l=2;l<=n;l*=2){ auto w=std::polar(1.f,float(-2*PI/l)); for(size_t i=0;i<n;i+=l){ std::complex<float> c(1,0); for(size_t k=0;k<l/2;k++){ auto u=a[i+k],v=a[i+k+l/2]*c; a[i+k]=u+v; a[i+k+l/2]=u-v; c*=w; }}}}
inline Stats analyse(const std::vector<float>& x,double sr){
  Stats s; size_t h=size_t(sr*.005); if(x.size()<size_t(sr*3))return s;
  std::vector<float> e; for(size_t i=0;i+h<=x.size();i+=h){ double q=0; for(size_t j=i;j<i+h;j++)q+=x[j]*x[j]; e.push_back(float(10*std::log10(q/h+1e-10))); }
  float top=pct(e,.95f); if(top<-60)return s;
  std::vector<float> act; for(float v:e)if(v>top-35)act.push_back(v);
  s.spread=pct(act,.9f)-pct(act,.3f); s.level=pct(act,.5f);
  const size_t N=4096; double sum[8]{};
  for(size_t i=0;i+N<=x.size();i+=N){ std::vector<std::complex<float>> a(N); double q=0; for(size_t j=0;j<N;j++){ q+=x[i+j]*x[i+j]; a[j]=x[i+j]*float(.5-.5*std::cos(2*PI*j/N)); }
    if(10*std::log10(q/N+1e-10)<top-25)continue; fft(a);
    for(int b=0;b<8;b++){ size_t lo=size_t(BANDS[b]/1.414*N/sr), hi=std::min(N/2,size_t(BANDS[b]*1.414*N/sr)+1); double p=0; for(size_t k=lo;k<hi;k++)p+=std::norm(a[k]); if(hi>lo)sum[b]+=p/(hi-lo); }}
  for(int b=0;b<8;b++)s.spec[b]=float(10*std::log10(sum[b]+1e-12));
  std::vector<float> d(e.size(),0); double m=0; for(size_t i=1;i<e.size();i++){ d[i]=std::max(0.f,std::max(e[i],-50.f)-std::max(e[i-1],-50.f)); m+=d[i]; }
  m/=d.size(); double z=1e-9; for(auto& v:d){ v-=float(m); z+=v*v; }
  double best=0; int lag=0; for(int L=16;L<=160;L++){ double c=0; for(size_t i=L;i<d.size();i++)c+=d[i]*d[i-L]; if(c/z>best*1.05){ best=c/z; lag=L; }}
  if(best>.08){ s.delay=lag*.005f; s.delayMix=float(std::min(best,.35)); }
  std::vector<float> t; for(size_t i=1;i<e.size();i++)if(e[i-1]>top-12&&e[i]<=top-12){ size_t j=i; while(j+1<e.size()&&e[j]>top-32&&e[j]<top-9)j++; if(e[j]<=top-32)t.push_back((j-i)*.015f); }
  if(!t.empty())s.decay=std::clamp(pct(t,.5f),.2f,3.f);
  s.ok=true; return s; }
inline Chain fitChain(const Stats& r,const Stats& v){ Chain c; float m=0,d[8]; for(int i=0;i<8;i++){ d[i]=r.spec[i]-(v.ok?v.spec[i]:r.spec[i]); m+=d[i]/8; }
  for(int i=0;i<8;i++)c.eq[i]=std::clamp((d[i]-m)*.7f,-12.f,12.f);
  c.ratio=std::clamp((v.ok?v.spread:18.f)/std::max(r.spread,1.f),1.f,6.f); c.threshold=std::clamp(v.ok?v.level:-24.f,-50.f,-10.f);
  c.delay=r.delay; c.delayMix=r.delayMix; c.decay=r.decay; c.reverbMix=std::clamp((r.decay-.2f)*.12f,.03f,.3f); return c; }
inline bool inScale(int note,int key,bool minor){ int d=((note-key)%12+12)%12; return (minor?0x5AD:0xAB5)>>d&1; }
inline float snap(float midi,int key,bool minor){ float best=midi,dist=99; for(int n=int(midi)-3;n<=int(midi)+4;n++)if(inScale(n,key,minor)&&std::fabs(n-midi)<dist){ dist=std::fabs(n-midi); best=float(n); } return best; }
struct Tuner {
  std::vector<float> buf=std::vector<float>(16384,0), win=std::vector<float>(2048,0);
  double sr=44100; int w=0,n=0; float phase=0,ratio=1,target=1,size=1200,sizeT=1200;
  void detect(int key,bool minor){ int lo=int(sr/900), hi=std::min(int(sr/70),1023); std::vector<float>& x=win; for(int i=0;i<2048;i++)x[i]=buf[(w-2048+i)&16383];
    double run=0; int found=0; float prev=1; static thread_local float d[1024];
    for(int L=1;L<=hi;L++){ double q=0; for(int i=0;i<1024;i++){ float y=x[i]-x[i+L]; q+=y*y; } run+=q; d[L]=float(run>0?q*L/run:1); if(L>lo&&prev<.15f&&d[L]>prev){ found=L-1; break; } prev=d[L]; }
    if(!found){ target=1; return; }
    float a=d[found-1],b=d[found],c=d[found+1],den=a-2*b+c, per=found+(den!=0?.5f*(a-c)/den:0);
    float midi=float(69+12*std::log2(sr/per/440)); target=float(std::pow(2,(snap(midi,key,minor)-midi)/12));
    float k=std::max(1.f,std::round(float(sr)*.03f/(2*per))); sizeT=2*per*k; }
  float read(float delay){ float p=w-delay; int i=int(std::floor(p)); float f=p-i; return buf[i&16383]*(1-f)+buf[(i+1)&16383]*f; }
  float process(float in,int key,bool minor){ buf[w&16383]=in; if(++n>=512){ n=0; detect(key,minor); }
    ratio+=(target-ratio)*.004f; size+=(sizeT-size)*.001f; phase+=(1-ratio)/size; phase-=std::floor(phase);
    float p2=phase<.5f?phase+.5f:phase-.5f, g=float(std::sin(PI*phase)); g*=g;
    float out=g*read(2+phase*size)+(1-g)*read(2+p2*size); w=(w+1)&16383; return out; }
};
inline void findKey(const std::vector<float>& x,double sr,int& key,bool& minor){
  double ch[12]{}; for(size_t i=0;i+8192<=x.size();i+=8192)for(int m=48;m<84;m++){ double cf=2*std::cos(2*PI*440*std::pow(2,(m-69)/12.0)/sr),s1=0,s2=0; for(int j=0;j<8192;j++){ double s0=x[i+j]+cf*s1-s2; s2=s1; s1=s0; } ch[m%12]+=std::sqrt(std::max(0.0,s1*s1+s2*s2-cf*s1*s2)); }
  const double P[2][12]={{6.35,2.23,3.48,2.33,4.38,4.09,2.52,5.19,2.39,3.66,2.29,2.88},{6.33,2.68,3.52,5.38,2.6,3.53,2.54,4.75,3.98,2.69,3.34,3.17}};
  double mean=0; for(double v:ch)mean+=v/12; double best=-1e18;
  for(int m=0;m<2;m++){ double pm=0,norm=0; for(double v:P[m])pm+=v/12; for(double v:P[m])norm+=(v-pm)*(v-pm);
    for(int k=0;k<12;k++){ double s=0; for(int i=0;i<12;i++)s+=(ch[(k+i)%12]-mean)*(P[m][i]-pm); s/=std::sqrt(norm); if(s>best){ best=s; key=k; minor=m==1; }}}}
