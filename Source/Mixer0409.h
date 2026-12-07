#pragma once
#include <algorithm>
#include <array>
#include <cmath>
namespace lb::mixer {
struct Compressor {
    double threshold=-18,ratio=4,attack=.01,release=.1,makeup=1,env=0,thresholdLinear=0.12589254117941673;
    std::array<double,5> target{};int remaining=0;bool configured=false;
    bool configure(double rate,double t,double r,double attackMs,double releaseMs,double makeupDb) noexcept {
        if(!std::isfinite(rate)||rate<8000||rate>192000||!std::isfinite(t)||t< -60||t>0||!std::isfinite(r)||r<1||r>20||
        !std::isfinite(attackMs)||attackMs<.1||attackMs>200||!std::isfinite(releaseMs)||releaseMs<5||releaseMs>2000||
        !std::isfinite(makeupDb)||std::abs(makeupDb)>24)return false;
        target={t,r,std::exp(-1000/(rate*attackMs)),std::exp(-1000/(rate*releaseMs)),std::pow(10.,makeupDb/20)};
        if(!configured){threshold=target[0];ratio=target[1];attack=target[2];release=target[3];makeup=target[4];configured=true;thresholdLinear=std::pow(10.,threshold/20.);remaining=0;}else remaining=std::max(1,int(rate*.01));return true;
    }
    void reset() noexcept {env=0;configured=false;remaining=0;}
    void process(float& l,float& r) noexcept {
        if(remaining>0){const double n=remaining--;threshold+=(target[0]-threshold)/n;ratio+=(target[1]-ratio)/n;attack+=(target[2]-attack)/n;release+=(target[3]-release)/n;makeup+=(target[4]-makeup)/n;thresholdLinear=std::pow(10.,threshold/20.);}
        const double peak=std::max(std::abs(l),std::abs(r)),a=peak>env?attack:release;
        env=a*env+(1-a)*peak;
        if(ratio==1.0||env<=thresholdLinear){const float g=static_cast<float>(makeup);l*=g;r*=g;return;}
        const double db=20*std::log10(std::max(1e-12,env));
        const double reduction=std::max(0.,db-threshold)*(1-1/ratio);
        const float g=static_cast<float>(makeup*std::pow(10.,-reduction/20));
        l*=g;r*=g;
    }
};
}
