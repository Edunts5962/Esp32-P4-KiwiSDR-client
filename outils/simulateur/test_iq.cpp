// essai PC du demodulateur IQ Expert (AM synchrone sous evanouissement selectif)
// g++ -O2 -I../../kiwi_console test_iq.cpp ../../kiwi_console/iq_local.cpp -o test_iq && ./test_iq
#include "iq_local.h"
#include <cstdio>
#include <cmath>
#include <random>
#include <vector>
int main(){
  const float fs=12000; std::mt19937 g(1); std::normal_distribution<float> nd(0,1);
  for (int cas=0; cas<4; cas++){
    iql::Demod d; d.regler(0,fs);
    float off = cas==0?0:(cas==1?37:(cas==2?-120:37));
    float snr_noise = cas==3? 0.3f:0.02f;   // relative noise
    std::vector<float> out, env; double ph=0; float dce=0;
    int N=12000*6;
    for(int n=0;n<N;n++){
      float t=n/fs;
      float m = 0.5f*sinf(2*M_PI*1000*t);
      float A = 3000;
      // selective fading: carrier fades 0.3 Hz deep
      float car = (cas>=1)? (0.55f+0.45f*cosf(2*M_PI*0.3f*t)) : 1.f;
      ph += 2*M_PI*off/fs;
      // DSB: carrier*car + sidebands constant
      float I = A*(car + m)*cosf(ph) + A*snr_noise*nd(g);
      float Q = A*(car + m)*sinf(ph) + A*snr_noise*nd(g);
      out.push_back(d.echantillon(I,Q)); float a=sqrtf(I*I+Q*Q); dce+=(a-dce)*0.01f; env.push_back(a-dce);
    }
    // measure 1 kHz component vs residual over last 2 s
    int s0=N-24000; double sc=0,ss=0,tot=0, mean=0;
    for(int n=s0;n<N;n++) mean+=out[n]; mean/=(N-s0);
    for(int n=s0;n<N;n++){double y=out[n]-mean; float t=n/fs; sc+=y*cos(2*M_PI*1000*t); ss+=y*sin(2*M_PI*1000*t); tot+=y*y;}
    double a2 = 2*(sc*sc+ss*ss)/(N-s0); double p1=a2/2/(N-s0)*0+ (2*(sc*sc+ss*ss)/((double)(N-s0)*(N-s0)));
    double ptot=tot/(N-s0);
    auto mes=[&](std::vector<float>&o){double mean=0;for(int n=s0;n<N;n++)mean+=o[n];mean/=(N-s0);double c=0,s_=0,t=0;for(int n=s0;n<N;n++){double y=o[n]-mean;float tt=n/fs;c+=y*cos(2*M_PI*1000*tt);s_+=y*sin(2*M_PI*1000*tt);t+=y*y;}double p=2*(c*c+s_*s_)/((double)(N-s0)*(N-s0));double pt=t/(N-s0);return 10*log10(p/(pt-p));};
    printf("   enveloppe seule : SINAD %.1f dB\n", mes(env));
    printf("cas %d off %.0f : accroche %.2f ecart %.1f Hz  1kHz=%.0f%% de l'energie (SINAD %.1f dB)\n",cas,off,d.accroche(),d.ecart_hz(), 100*p1/ptot, 10*log10(p1/(ptot-p1)));
  }
  // envelope-only comparison under fading: simple envelope detector
}
