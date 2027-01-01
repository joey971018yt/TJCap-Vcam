#include "ios_vcam/shared_ipc.h"
#include <cstdio>
#include <cmath>
using namespace ios_vcam;
int main(){
    for (int ppm : {-150, 0, 150}) {
        double queued = 2400;
        double peak = 0;
        unsigned corrections = 0;
        for (int i=0;i<720000;++i) {
            const uint64_t video = 1000000000ULL + i * 10000000ULL;
            const auto input = uint64_t(std::llround(queued));
            const int slew = AudioSlew(video+50000000ULL, video, 0, input, 480);
            if(slew) ++corrections;
            queued += 480.0*ppm/1000000.0 - slew;
            if (queued<480 || queued>7200) return 1;
            peak=std::max(peak, std::abs(queued-2400)/48);
        }
        std::printf("Simulated 2h: %+d ppm, max modeled offset %.3f ms, %u corrections\n",ppm,peak,corrections);
        if(peak>30.1 || ((ppm==0) != (corrections==0))) return 2;
    }
}
