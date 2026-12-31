#include "../LocalLib/LampCue.h"
#include <cassert>
int main() {
    LampCue q;
    unsigned tones=0,stops=0; int last=0;
    auto sound=[&](int hz,int ms){ last=hz; if(hz){assert(ms>0);++tones;}else ++stops; };
    q.queue(LampCue::Kind::Beep,0xfffffffeU,200);
    q.service(0xfffffffeU,true,sound);
    assert(tones==1 && last==1200);
    q.service(20,true,sound); assert(tones==1);
    for(int i=1;i<=12;++i)q.service(90*i,true,sound);
    assert(tones==10 && q.kind==LampCue::Kind::Idle);
    q.queue(LampCue::Kind::On,2000);q.service(2000,true,sound);assert(last==330);
    q.queue(LampCue::Kind::Off,2010);q.service(2010,true,sound);assert(last==392);
    q.service(2011,false,sound);assert(stops>0 && last==0);
    q.service(2400,true,sound);assert(last==0 && tones==12);
}
