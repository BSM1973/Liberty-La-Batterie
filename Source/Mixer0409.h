#pragma once
#include <algorithm>
#include <cmath>
namespace lb::mixer {
struct Compressor {
    double threshold=-18,ratio=4,attack=.01,release=.1,makeup=1,env=0;
    bool configure(double rate,double t,double r,double attackMs,double releaseMs,double makeupDb) noexcept {
        if(!std::isfinite(rate)||rate<8000||rate>192000||!std::isfinite(t)||t< -60||t>0||!std::isfinite(r)||r<1||r>20||
        !std::isfinite(attackMs)||attackMs<.1||attackMs>200||!std::isfinite(releaseMs)||releaseMs<5||releaseMs>2000||
        !std::isfinite(makeupDb)||std::abs(makeupDb)>24)return false;
        threshold=t;ratio=r;attack=std::exp(-1000/(rate*attackMs));release=std::exp(-1000/(rate*releaseMs));makeup=std::pow(10.,makeupDb/20);return true;
    }
    void reset() noexcept {env=0;}
    void process(float& l,float& r) noexcept {
        const double peak=std::max(std::abs(l),std::abs(r)),a=peak>env?attack:release;
        env=a*env+(1-a)*peak;
        const double db=20*std::log10(std::max(1e-12,env));
        const double reduction=std::max(0.,db-threshold)*(1-1/ratio);
        const float g=static_cast<float>(makeup*std::pow(10.,-reduction/20));
        l*=g;r*=g;
    }
};
}
